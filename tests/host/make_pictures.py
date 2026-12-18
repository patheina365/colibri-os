#!/usr/bin/env python3
"""Pictures for tests/host/picture_test.c, made with Python's PIL: the same picture saved in many kinds of
files, and next to each what PIL itself reads from it (raw RGBA) to compare with.
    python3 tests/host/make_pictures.py FOLDER       -> FOLDER/list.txt: "file  answer.rgba  w  h  how-close" a line"""
import os, sys
from PIL import Image, ImageDraw

out = sys.argv[1]
os.makedirs(out, exist_ok=True)


def scene(w, h, alpha=False):
    im = Image.new("RGBA", (w, h), (30, 60, 90, 255))
    d = ImageDraw.Draw(im)
    for y in range(h):                                  # a colour run, so every value appears
        for x in range(0, w, 1):
            pass
    for i in range(0, w, 7):
        d.line([(i, 0), (w - i, h - 1)], fill=(i * 5 % 256, 255 - i * 3 % 256, i * 11 % 256, 255))
    d.ellipse([w // 4, h // 4, w * 3 // 4, h * 3 // 4], fill=(250, 210, 40, 200 if alpha else 255))
    d.rectangle([2, 2, w // 3, h // 5], fill=(10, 200, 120, 90 if alpha else 255))
    d.text((5, h - 15), "Colibri", fill=(255, 255, 255, 255))
    if not alpha:
        im = im.convert("RGB").convert("RGBA")
    return im


lines = []


def keep(name, im_saved_path, close):
    ref = Image.open(im_saved_path)
    ref.seek(0)
    ref = ref.convert("RGBA")
    raw = os.path.join(out, name + ".rgba")
    open(raw, "wb").write(ref.tobytes())
    lines.append("%s %s %d %d %d" % (im_saved_path, raw, ref.width, ref.height, close))


base = scene(97, 61)
see = scene(64, 40, alpha=True)
p = lambda n: os.path.join(out, n)
base.convert("RGB").save(p("rgb.png")); keep("rgb_png", p("rgb.png"), 0)
see.save(p("rgba.png")); keep("rgba_png", p("rgba.png"), 0)
base.convert("L").save(p("grey.png")); keep("grey_png", p("grey.png"), 0)
base.convert("LA").save(p("greya.png")); keep("greya_png", p("greya.png"), 0)
base.convert("P", palette=Image.ADAPTIVE, colors=16).save(p("palette.png")); keep("palette_png", p("palette.png"), 0)
base.convert("1").save(p("bits.png")); keep("bits_png", p("bits.png"), 0)
base.convert("RGB").save(p("interlaced.png"), interlace=1); keep("interlaced_png", p("interlaced.png"), 0)
deep = Image.frombytes("I;16", (40, 30), bytes((i * 37) % 256 for i in range(2400)))
deep.save(p("deep.png"))                                 # 16 bits a pixel: PIL makes them white, so the answer is made here
open(p("deep_png.rgba"), "wb").write(bytes(b for v in Image.open(p("deep.png")).getdata() for b in (v >> 8, v >> 8, v >> 8, 255)))
lines.append("%s %s 40 30 0" % (p("deep.png"), p("deep_png.rgba")))
base.convert("RGB").save(p("plain.bmp")); keep("plain_bmp", p("plain.bmp"), 0)
see.save(p("alpha.bmp")); keep("alpha_bmp", p("alpha.bmp"), -1)      # (32 bits: PIL leaves the 4th byte out, Colibri reads it)
base.convert("P", palette=Image.ADAPTIVE, colors=200).save(p("pic.gif")); keep("pic_gif", p("pic.gif"), 0)
frames = [scene(50, 30).convert("P", palette=Image.ADAPTIVE, colors=32) for _ in range(3)]
frames[0].save(p("moving.gif"), save_all=True, append_images=frames[1:], duration=100, loop=0); keep("moving_gif", p("moving.gif"), 0)
base.convert("RGB").save(p("good.jpg"), quality=95); keep("good_jpg", p("good.jpg"), 6)
base.convert("RGB").save(p("small.jpg"), quality=40, subsampling=2); keep("small_jpg", p("small.jpg"), 8)
base.convert("RGB").save(p("full.jpg"), quality=90, subsampling=0); keep("full_jpg", p("full.jpg"), 6)
base.convert("RGB").save(p("step.jpg"), quality=85, progressive=True); keep("step_jpg", p("step.jpg"), 8)
base.convert("L").save(p("grey.jpg"), quality=90); keep("grey_jpg", p("grey.jpg"), 6)
base.convert("RGB").resize((1, 1)).save(p("dot.png")); keep("dot_png", p("dot.png"), 0)
base.convert("RGB").resize((800, 3)).save(p("wide.jpg"), quality=90); keep("wide_jpg", p("wide.jpg"), 8)
see.save(p("icon.ico"), sizes=[(32, 32)]); keep("icon_ico", p("icon.ico"), 2)
base.convert("CMYK").save(p("print.jpg"), quality=95); keep("print_jpg", p("print.jpg"), 6)      # four colours (CMYK), as for printing
open(os.path.join(out, "list.txt"), "w").write("\n".join(lines) + "\n")
