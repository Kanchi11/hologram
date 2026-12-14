#!/usr/bin/env python3
"""
Turn any photo into the two OLED pictures used by the hologram sketch.

  pip install pillow
  python3 tools/photo_to_oled.py my_photo.jpg > photos.h

Writes:
  US_BITMAP     96x64  "hologram" version - edges faded to black so it floats
  PHOTO_BITMAP  92x60  normal version, background kept, shown in a frame

Options:
  --rotate 90       rotate the photo first (degrees, clockwise)
  --top 0.1         where the crop starts, 0 = top of photo, 1 = bottom (default: centred)
"""
import argparse, sys
from PIL import Image, ImageOps, ImageDraw, ImageFilter, ImageChops, ImageEnhance


def crop_to(img, aspect, top):
    w, h = img.size
    if w / h > aspect:                      # too wide: trim the sides
        nw = int(h * aspect)
        x0 = (w - nw) // 2
        return img.crop((x0, 0, x0 + nw, h))
    nh = int(w / aspect)                    # too tall: trim top/bottom
    y0 = int((h - nh) * (0.5 if top is None else top))
    return img.crop((0, y0, w, y0 + nh))


def to_c_array(bw, name, comment):
    w, h = bw.size
    px, wb, out = bw.load(), (w + 7) // 8, []
    for y in range(h):
        for xb in range(wb):
            v = 0
            for bit in range(8):
                x = xb * 8 + bit
                if x < w and px[x, y]:
                    v |= 0x80 >> bit
            out.append(v)
    rows = ["  " + ", ".join("0x%02X" % v for v in out[i:i + wb]) + "," for i in range(0, len(out), wb)]
    return "// %s\nconst unsigned char %s[] PROGMEM = {\n%s\n};\n" % (comment, name, "\n".join(rows))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("photo")
    ap.add_argument("--rotate", type=float, default=0)
    ap.add_argument("--top", type=float, default=None)
    a = ap.parse_args()

    img = ImageOps.exif_transpose(Image.open(a.photo)).convert("RGB")
    if a.rotate:
        img = img.rotate(-a.rotate, expand=True)

    # hologram version: high contrast, soft oval mask so the background disappears
    c = crop_to(img, 96 / 64, a.top).resize((768, 512), Image.LANCZOS)
    g = ImageOps.autocontrast(ImageOps.grayscale(c), cutoff=1)
    mask = Image.new("L", g.size, 0)
    ImageDraw.Draw(mask).ellipse((0.05 * 768, 0.0, 0.95 * 768, 1.1 * 512), fill=255)
    mask = mask.filter(ImageFilter.GaussianBlur(30))
    holo = ImageEnhance.Contrast(ImageChops.multiply(g, mask)).enhance(1.6)
    holo = holo.resize((96, 64), Image.LANCZOS).convert("1")

    # normal version: whole picture, dithered
    c2 = crop_to(img, 92 / 60, a.top).resize((92, 60), Image.LANCZOS)
    g2 = ImageEnhance.Contrast(ImageOps.autocontrast(ImageOps.grayscale(c2), cutoff=1)).enhance(1.25)
    photo = g2.convert("1")

    sys.stdout.write("// Private: your own photos as OLED bitmaps (kept out of git by .gitignore)\n#pragma once\n\n")
    sys.stdout.write(to_c_array(holo, "US_BITMAP", '96x64 "hologram" picture') + "\n")
    sys.stdout.write(to_c_array(photo, "PHOTO_BITMAP", "92x60 framed photo"))


if __name__ == "__main__":
    main()
