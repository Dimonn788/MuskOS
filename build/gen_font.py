#!/usr/bin/env python3
"""Build the bitmap font used by the MuskOS live installer (musk-live).

The live image has no X11, no GTK and no font libraries, so the installer
draws everything itself.  This script pre-renders the DejaVu Sans glyphs
(ASCII + Cyrillic + a few symbols) into a compact binary blob that
musk-live memory-maps and blits.

Output: ui2/usr/share/muskos/musk-font.bin
"""
import os
import struct

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.join(os.path.dirname(HERE), 'muskos-0.4.0', 'src', 'assets')
if not os.path.isdir(ASSETS):
    ASSETS = os.path.join(os.path.dirname(os.path.dirname(HERE)), 'muskos-0.4.0', 'src', 'assets')
OUT = os.path.join(HERE, 'ui2', 'usr', 'share', 'muskos', 'musk-font.bin')

SIZES = [13, 16, 19, 22, 26, 32, 38, 46, 52]

CHARS = []
for c in range(0x20, 0x7F):
    CHARS.append(c)
for c in range(0x410, 0x450):
    CHARS.append(c)
CHARS += [0x401, 0x451, 0xAB, 0xBB, 0xD7, 0x2013, 0x2014, 0x2026, 0x2116,
          0x2022, 0x2713, 0x2192, 0x2264, 0x2265, 0xA9, 0x2116]


def render(font_path, px):
    font = ImageFont.truetype(font_path, px)
    ascent, descent = font.getmetrics()
    line = ascent + descent
    glyphs = []
    blob = bytearray()
    for cp in sorted(set(CHARS)):
        ch = chr(cp)
        adv = int(round(font.getlength(ch)))
        if cp == 0x20:
            glyphs.append((cp, 0, 0, 0, 0, adv, 0))
            continue
        bbox = font.getbbox(ch, anchor='ls')
        if bbox is None:
            glyphs.append((cp, 0, 0, 0, 0, adv, 0))
            continue
        x0, y0, x1, y1 = bbox
        w, h = x1 - x0, y1 - y0
        if w <= 0 or h <= 0:
            glyphs.append((cp, 0, 0, 0, 0, adv, 0))
            continue
        pad = 2
        img = Image.new('L', (w + 2 * pad, h + 2 * pad), 0)
        d = ImageDraw.Draw(img)
        d.text((pad - x0, pad - y0), ch, font=font, fill=255, anchor='ls')
        img = img.crop((pad, pad, pad + w, pad + h))
        data = img.tobytes()
        off = len(blob)
        blob += data
        glyphs.append((cp, x0, y0, w, h, adv, off))
    return ascent, descent, line, glyphs, bytes(blob)


def main():
    reg = os.path.join(ASSETS, 'DejaVuSans.ttf')
    if not os.path.exists(reg):
        raise SystemExit('font not found: ' + reg)
    out = bytearray(b'MUSKFN01')
    out += struct.pack('<II', len(SIZES), 0)
    for px in SIZES:
        ascent, descent, line, glyphs, blob = render(reg, px)
        out += struct.pack('<IIII', px, ascent, descent, line)
        out += struct.pack('<I', len(glyphs))
        for (cp, bx, by, w, h, adv, off) in glyphs:
            out += struct.pack('<IiiIIII', cp, bx, by, w, h, adv, off)
        out += struct.pack('<I', len(blob))
        out += blob
        # keep each font 4-byte aligned
        while len(out) % 4:
            out += b'\0'
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, 'wb') as f:
        f.write(out)
    print('wrote', OUT, len(out), 'bytes')


if __name__ == '__main__':
    main()
