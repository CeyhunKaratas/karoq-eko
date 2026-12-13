"""TrueType fonttan TFT_eSPI "smooth font" (.vlw) dizisi üretir (C başlık dosyası).

Kullanım: python tools/make_vlw.py FONT.ttf PIKSEL AD KARAKTERLER ÇIKTI.h
  KARAKTERLER: "ascii" (32-126) ya da düz karakter listesi, ör. "0123456789.-"

VLW biçimi (büyük endian int32):
  başlık: glif sayısı, sürüm, boyut, 0, ascent, descent
  glif başına: unicode, yükseklik, genişlik, xAdvance, dY (taban çizgisinden yukarı), dX, 0
  ardından sırayla her glifin 8 bit alfa bitmap'i (genişlik × yükseklik)
"""
import struct
import sys

from PIL import Image, ImageDraw, ImageFont


def build(ttf, px, chars):
    font = ImageFont.truetype(ttf, px)
    ascent, descent = font.getmetrics()
    metrics, bitmaps = [], []
    for ch in chars:
        adv = round(font.getlength(ch))
        x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")
        w, h = max(0, x1 - x0), max(0, y1 - y0)
        if ch == " " or w == 0 or h == 0:
            w = h = 0
            x0 = y0 = 0
            data = b""
        else:
            img = Image.new("L", (w, h), 0)
            ImageDraw.Draw(img).text((-x0, -y0), ch, font=font, fill=255, anchor="ls")
            data = img.tobytes()
        metrics.append(struct.pack(">7i", ord(ch), h, w, adv, -y0, x0, 0))
        bitmaps.append(data)
    head = struct.pack(">6i", len(chars), 11, px, 0, ascent, descent)
    return head + b"".join(metrics) + b"".join(bitmaps)


def main():
    ttf, px, name, chars, out = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5]
    if chars == "ascii":
        chars = "".join(chr(c) for c in range(32, 127))
    chars = "".join(sorted(set(chars)))
    blob = build(ttf, px, chars)
    lines = [f"// {name}: {ttf.split('/')[-1].split(chr(92))[-1]} {px}px, {len(chars)} glif, {len(blob)} bayt",
             "// tools/make_vlw.py ile üretildi. Elle düzenleme.",
             "#pragma once", "#include <pgmspace.h>",
             f"const uint8_t {name}[] PROGMEM = {{"]
    for i in range(0, len(blob), 24):
        lines.append("  " + ",".join(f"0x{b:02X}" for b in blob[i:i + 24]) + ",")
    lines.append("};")
    with open(out, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print(out, len(blob), "bytes")


if __name__ == "__main__":
    main()
