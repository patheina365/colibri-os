#!/usr/bin/env python3
"""Puts the dead hummingbird of the Colibri font (U+E001) into the kernel as a
picture, for the crash screen: kernel/deadbird_data.h (normal and Retina size).

Usage:  python3 deadbird.py system/fonts/Colibri.ttf kernel/deadbird_data.h"""
import sys
from PIL import Image, ImageDraw, ImageFont


def picture(font_path, width):
    f = ImageFont.truetype(font_path, width)            # the glyph is about one em wide
    box = f.getbbox("")
    img = Image.new("L", (box[2] - box[0] + 4, box[3] - box[1] + 4), 0)
    ImageDraw.Draw(img).text((2 - box[0], 2 - box[1]), "", font=f, fill=255)
    return img.resize((width, img.height * width // img.width), Image.LANCZOS)


def main():
    out = ["/* made by tools/deadbird.py from the Colibri font -- do not edit */"]
    for name, w in (("deadbird", 280), ("deadbird_2x", 560)):
        img = picture(sys.argv[1], w)
        data = img.tobytes()
        out.append("#define %s_W %d\n#define %s_H %d" % (name.upper(), img.width, name.upper(), img.height))
        out.append("static const unsigned char %s[%d] = {" % (name, len(data)))
        for i in range(0, len(data), 32):
            out.append("    " + ",".join(str(b) for b in data[i:i + 32]) + ",")
        out.append("};")
    open(sys.argv[2], "w").write("\n".join(out) + "\n")
    print("  Picture    dead hummingbird for the crash screen")


if __name__ == "__main__":
    main()
