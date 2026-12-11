#!/usr/bin/env python3
"""Generate MuskOS wallpapers and panel icons (Pillow + numpy, no external assets)."""
import math
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'assets')
WP = os.path.join(OUT, 'wallpapers')
IC = os.path.join(OUT, 'icons')

W, H = 1920, 1080

YY, XX = np.mgrid[0:H, 0:W].astype(np.float32)
NX = XX / W
NY = YY / H


def render(spec, seed=1):
    rng = np.random.default_rng(seed)
    top = np.array(spec.get('top', (6, 7, 12)), dtype=np.float32)
    bot = np.array(spec.get('bottom', (10, 11, 18)), dtype=np.float32)
    t = (NY ** 0.85)[..., None]
    img = top + (bot - top) * t

    for cx, cy, rx, ry, color, amp in spec.get('glows', []):
        dx = (NX - cx) / rx
        dy = (NY - cy) / ry
        g = np.exp(-(dx * dx + dy * dy) * 2.0) * amp
        img += np.array(color, dtype=np.float32) * g[..., None]

    for y0, ay, freq, phase, width, color, amp in spec.get('ribbons', []):
        yline = y0 + ay * np.sin(freq * 2 * math.pi * NX + phase)
        band = np.exp(-(((NY - yline) / width) ** 2)) * amp
        # fade the ribbon out towards the right so it does not look like a stripe
        band *= 0.35 + 0.65 * np.clip(1.15 - NX, 0, 1)
        img += np.array(color, dtype=np.float32) * band[..., None]

    stars = spec.get('stars', 0)
    if stars:
        pts = rng.random((stars, 2))
        for x, y in pts:
            px, py = int(x * (W - 1)), int(y * (H - 1))
            r = rng.integers(0, 3)
            a = float(rng.uniform(0.15, 0.85))
            y0, y1 = max(0, py - r), min(H, py + r + 1)
            x0, x1 = max(0, px - r), min(W, px + r + 1)
            img[y0:y1, x0:x1] += np.array([200, 215, 255], dtype=np.float32) * a

    # vignette
    r = ((NX - 0.5) * 1.05) ** 2 + ((NY - 0.5) * 0.95) ** 2
    img *= (1.0 - spec.get('vignette', 0.55) * np.clip(r, 0, 1.4))[..., None]

    # grain
    grain = spec.get('grain', 2.0)
    if grain:
        img += rng.normal(0, grain, img.shape).astype(np.float32)

    img = np.clip(img, 0, 255).astype(np.uint8)
    return Image.fromarray(img, 'RGB')


WALLPAPERS = {
    'aurora': dict(
        top=(4, 6, 11), bottom=(10, 8, 11), vignette=0.68, grain=0, stars=300,
        glows=[
            (0.12, 0.02, 0.70, 0.55, (120, 84, 36), 0.52),
            (0.86, 0.16, 0.55, 0.45, (26, 78, 92), 0.34),
            (0.52, 1.02, 0.85, 0.50, (62, 42, 22), 0.26),
        ],
        ribbons=[
            (0.27, 0.05, 1.5, 0.6, 0.050, (214, 170, 96), 0.24),
            (0.36, 0.04, 1.1, 2.5, 0.060, (48, 126, 138), 0.16),
            (0.52, 0.03, 1.8, 4.1, 0.040, (150, 108, 58), 0.10),
        ]),
    'ember': dict(
        top=(10, 6, 5), bottom=(17, 9, 6), vignette=0.70, grain=0, stars=90,
        glows=[
            (0.18, 0.86, 0.62, 0.48, (190, 84, 28), 0.44),
            (0.78, 0.62, 0.46, 0.42, (128, 40, 26), 0.34),
            (0.52, 0.10, 0.60, 0.38, (86, 44, 26), 0.24),
        ],
        ribbons=[
            (0.80, 0.03, 1.3, 1.0, 0.032, (242, 158, 74), 0.28),
            (0.72, 0.04, 0.9, 3.6, 0.046, (206, 92, 42), 0.20),
        ]),
    'graphite': dict(
        top=(10, 12, 16), bottom=(16, 18, 23), vignette=0.55, grain=0, stars=0,
        glows=[
            (0.10, 0.00, 0.60, 0.50, (108, 86, 56), 0.22),
            (0.94, 0.96, 0.60, 0.48, (44, 62, 78), 0.22),
        ],
        ribbons=[
            (0.44, 0.02, 0.7, 0.5, 0.090, (74, 70, 62), 0.10),
        ]),
    'ocean': dict(
        top=(3, 9, 14), bottom=(5, 17, 22), vignette=0.66, grain=0, stars=160,
        glows=[
            (0.24, 0.84, 0.62, 0.48, (12, 104, 108), 0.42),
            (0.82, 0.20, 0.52, 0.42, (22, 64, 112), 0.32),
            (0.10, 0.10, 0.45, 0.38, (120, 92, 48), 0.18),
        ],
        ribbons=[
            (0.60, 0.04, 1.4, 0.8, 0.046, (44, 186, 178), 0.24),
            (0.68, 0.03, 1.1, 3.2, 0.036, (44, 118, 196), 0.18),
        ]),
    'musk': dict(
        top=(6, 6, 9), bottom=(10, 8, 10), vignette=0.72, grain=0, stars=120,
        glows=[
            (0.50, 0.46, 0.46, 0.42, (150, 108, 52), 0.40),
            (0.20, 0.14, 0.44, 0.36, (84, 60, 30), 0.26),
            (0.84, 0.86, 0.46, 0.38, (92, 46, 32), 0.22),
        ],
        ribbons=[]),
    'midnight': dict(
        top=(4, 5, 10), bottom=(7, 9, 16), vignette=0.66, grain=0, stars=420,
        glows=[
            (0.72, 0.08, 0.52, 0.46, (52, 60, 128), 0.34),
            (0.16, 0.62, 0.64, 0.52, (22, 34, 76), 0.30),
            (0.52, 0.96, 0.70, 0.40, (122, 92, 52), 0.18),
        ],
        ribbons=[
            (0.30, 0.03, 1.2, 2.1, 0.040, (126, 140, 246), 0.16),
            (0.58, 0.04, 1.6, 5.0, 0.052, (88, 104, 190), 0.12),
        ]),
    'sand': dict(
        top=(14, 11, 8), bottom=(24, 18, 12), vignette=0.60, grain=0, stars=0,
        glows=[
            (0.18, 0.20, 0.66, 0.50, (196, 152, 92), 0.30),
            (0.84, 0.78, 0.58, 0.50, (146, 92, 48), 0.26),
        ],
        ribbons=[
            (0.46, 0.03, 0.9, 1.4, 0.070, (232, 194, 138), 0.12),
        ]),
    'forest': dict(
        top=(3, 9, 7), bottom=(6, 15, 11), vignette=0.64, grain=0, stars=80,
        glows=[
            (0.22, 0.80, 0.60, 0.50, (24, 96, 62), 0.36),
            (0.80, 0.28, 0.50, 0.42, (104, 122, 52), 0.22),
            (0.10, 0.16, 0.42, 0.36, (70, 58, 30), 0.18),
        ],
        ribbons=[
            (0.62, 0.04, 1.3, 2.8, 0.044, (96, 196, 128), 0.16),
        ]),
    'violet': dict(
        top=(8, 5, 12), bottom=(12, 7, 18), vignette=0.68, grain=0, stars=220,
        glows=[
            (0.26, 0.18, 0.58, 0.46, (108, 56, 148), 0.36),
            (0.82, 0.74, 0.52, 0.46, (62, 36, 108), 0.30),
            (0.52, 0.98, 0.66, 0.38, (150, 96, 62), 0.16),
        ],
        ribbons=[
            (0.38, 0.04, 1.5, 3.3, 0.048, (186, 122, 236), 0.18),
        ]),
    'ice': dict(
        top=(6, 10, 14), bottom=(10, 16, 21), vignette=0.62, grain=0, stars=260,
        glows=[
            (0.18, 0.10, 0.56, 0.44, (110, 150, 176), 0.30),
            (0.84, 0.48, 0.52, 0.44, (48, 96, 126), 0.26),
            (0.46, 0.96, 0.68, 0.40, (120, 100, 70), 0.14),
        ],
        ribbons=[
            (0.44, 0.03, 1.1, 0.9, 0.046, (176, 210, 226), 0.14),
        ]),
}


def make_wallpapers():
    os.makedirs(WP, exist_ok=True)
    for i, (name, spec) in enumerate(WALLPAPERS.items()):
        img = render(spec, seed=100 + i)
        if name == 'musk':
            logo = draw_logo(360, color=(217, 174, 99))
            glow = logo.filter(ImageFilter.GaussianBlur(40))
            mask = glow.split()[3].point(lambda v: int(v * 0.22))
            base = img.convert('RGBA')
            layer = Image.new('RGBA', (W, H), (0, 0, 0, 0))
            layer.paste(glow, ((W - 360) // 2, (H - 360) // 2), mask)
            base = Image.alpha_composite(base, layer)
            sharp = Image.new('RGBA', (W, H), (0, 0, 0, 0))
            sharp.paste(logo, ((W - 360) // 2, (H - 360) // 2), logo)
            a = sharp.split()[3].point(lambda v: int(v * 0.10))
            sharp.putalpha(a)
            base = Image.alpha_composite(base, sharp)
            img = base.convert('RGB')
        img.save(os.path.join(WP, name + '.png'), optimize=True)


# ---------------------------------------------------------------- icons
def icon_canvas(size=192):
    img = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    return img, ImageDraw.Draw(img)


def draw_logo(size=192, color=(255, 255, 255)):
    img, d = icon_canvas(size)
    s = size / 192.0
    w = 26 * s
    for p in ([(30, 150), (30, 46), (66, 46), (96, 104)],
              [(162, 150), (162, 46), (126, 46), (96, 104)],
              [(96, 104), (96, 150)]):
        d.line([(x * s, y * s) for x, y in p], fill=color + (255,), width=int(w), joint='curve')
    r = w / 2
    for x, y in [(30, 150), (162, 150), (30, 46), (162, 46), (96, 150)]:
        d.ellipse([x * s - r, y * s - r, x * s + r, y * s + r], fill=color + (255,))
    return img


def draw_terminal(size=192, color=(230, 233, 240)):
    img, d = icon_canvas(size)
    s = size / 192.0
    d.rounded_rectangle([18 * s, 30 * s, 174 * s, 162 * s], radius=18 * s,
                        outline=color + (255,), width=int(12 * s))
    d.line([(52 * s, 74 * s), (78 * s, 96 * s), (52 * s, 118 * s)], fill=color + (255,),
           width=int(12 * s), joint='curve')
    d.line([(96 * s, 122 * s), (134 * s, 122 * s)], fill=color + (255,), width=int(12 * s))
    return img


def draw_files(size=192, color=(230, 233, 240)):
    img, d = icon_canvas(size)
    s = size / 192.0
    d.rounded_rectangle([20 * s, 44 * s, 172 * s, 158 * s], radius=16 * s,
                        outline=color + (255,), width=int(11 * s))
    d.line([(20 * s, 72 * s), (172 * s, 72 * s)], fill=color + (255,), width=int(9 * s))
    d.rounded_rectangle([20 * s, 30 * s, 84 * s, 52 * s], radius=10 * s, fill=color + (255,))
    return img


def draw_browser(size=192, color=(230, 233, 240)):
    img, d = icon_canvas(size)
    s = size / 192.0
    d.ellipse([24 * s, 24 * s, 168 * s, 168 * s], outline=color + (255,), width=int(11 * s))
    d.ellipse([74 * s, 24 * s, 118 * s, 168 * s], outline=color + (255,), width=int(9 * s))
    d.line([(24 * s, 96 * s), (168 * s, 96 * s)], fill=color + (255,), width=int(9 * s))
    return img


def draw_settings(size=192, color=(230, 233, 240)):
    img, d = icon_canvas(size)
    s = size / 192.0
    for y, k in ((54, 0.66), (96, 0.34), (138, 0.55)):
        d.line([(28 * s, y * s), (164 * s, y * s)], fill=color + (255,), width=int(10 * s))
        cx = (28 + (164 - 28) * k) * s
        d.ellipse([cx - 18 * s, y * s - 18 * s, cx + 18 * s, y * s + 18 * s],
                  outline=color + (255,), width=int(11 * s))
    return img


def draw_power(size=192, color=(230, 233, 240)):
    img, d = icon_canvas(size)
    s = size / 192.0
    d.arc([34 * s, 40 * s, 158 * s, 164 * s], start=300, end=240, fill=color + (255,),
          width=int(13 * s))
    d.line([(96 * s, 26 * s), (96 * s, 96 * s)], fill=color + (255,), width=int(13 * s))
    return img


def draw_sound(size=192, color=(230, 233, 240)):
    img, d = icon_canvas(size)
    s = size / 192.0
    d.polygon([(28 * s, 76 * s), (62 * s, 76 * s), (90 * s, 48 * s),
               (90 * s, 144 * s), (62 * s, 116 * s), (28 * s, 116 * s)],
              fill=color + (255,))
    for r in (24, 46):
        d.arc([(90 - r) * s, (96 - r) * s, (90 + r) * s, (96 + r) * s],
              start=-50, end=50, fill=color + (255,), width=int(10 * s))
    return img


def draw_calendar(size=192, color=(230, 233, 240)):
    img, d = icon_canvas(size)
    s = size / 192.0
    d.rounded_rectangle([24 * s, 40 * s, 168 * s, 164 * s], radius=16 * s,
                        outline=color + (255,), width=int(10 * s))
    d.line([(24 * s, 78 * s), (168 * s, 78 * s)], fill=color + (255,),
           width=int(9 * s))
    d.line([(60 * s, 26 * s), (60 * s, 54 * s)], fill=color + (255,),
           width=int(11 * s))
    d.line([(132 * s, 26 * s), (132 * s, 54 * s)], fill=color + (255,),
           width=int(11 * s))
    for y in (104, 132):
        for x in (54, 84, 114, 144):
            d.ellipse([x * s - 7 * s, y * s - 7 * s, x * s + 7 * s, y * s + 7 * s],
                      fill=color + (255,))
    return img


def draw_installer(size=192, color=(230, 233, 240)):
    img, d = icon_canvas(size)
    s = size / 192.0
    d.line([(96 * s, 26 * s), (96 * s, 112 * s)], fill=color + (255,),
           width=int(14 * s))
    d.line([(58 * s, 78 * s), (96 * s, 118 * s), (134 * s, 78 * s)],
           fill=color + (255,), width=int(14 * s), joint='curve')
    d.line([(32 * s, 142 * s), (160 * s, 142 * s)], fill=color + (255,),
           width=int(11 * s))
    d.line([(32 * s, 142 * s), (32 * s, 164 * s)], fill=color + (255,),
           width=int(11 * s))
    d.line([(160 * s, 142 * s), (160 * s, 164 * s)], fill=color + (255,),
           width=int(11 * s))
    return img


def draw_vpn(size=192, color=(230, 233, 240)):
    img, d = icon_canvas(size)
    s = size / 192.0
    d.line([(96 * s, 22 * s), (160 * s, 46 * s), (160 * s, 100 * s),
            (96 * s, 170 * s), (32 * s, 100 * s), (32 * s, 46 * s),
            (96 * s, 22 * s)],
           fill=color + (255,), width=int(9 * s), joint='curve')
    d.ellipse([84 * s, 70 * s, 108 * s, 94 * s], fill=color + (255,))
    d.polygon([(88 * s, 90 * s), (104 * s, 90 * s), (110 * s, 126 * s),
               (82 * s, 126 * s)], fill=color + (255,))
    return img


def make_icons():
    os.makedirs(IC, exist_ok=True)
    specs = {'logo': draw_logo, 'terminal': draw_terminal, 'files': draw_files,
             'browser': draw_browser, 'settings': draw_settings, 'power': draw_power,
             'sound': draw_sound, 'calendar': draw_calendar,
             'installer': draw_installer, 'vpn': draw_vpn}
    gold = (217, 174, 99)
    for name, fn in specs.items():
        big = fn(192)
        big.resize((48, 48), Image.LANCZOS).save(os.path.join(IC, name + '.png'))
        big.resize((128, 128), Image.LANCZOS).save(os.path.join(IC, name + '-128.png'))
    for name in ('logo', 'installer'):
        big = specs[name](192, color=gold)
        big.resize((48, 48), Image.LANCZOS).save(os.path.join(IC, name + '-gold.png'))
        big.resize((128, 128), Image.LANCZOS).save(os.path.join(IC, name + '-gold-128.png'))


if __name__ == '__main__':
    make_wallpapers()
    make_icons()
    total = 0
    for root, _, files in os.walk(OUT):
        for f in sorted(files):
            p = os.path.join(root, f)
            total += os.path.getsize(p)
            print('%-42s %7d' % (os.path.relpath(p, OUT), os.path.getsize(p)))
    print('total', total)
