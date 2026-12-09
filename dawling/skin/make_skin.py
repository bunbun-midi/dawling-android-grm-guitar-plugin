#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# GRM Guitar for DAWLing: its skin's images, drawn from code (run again after changing anything here):
#   python3 dawling/skin/make_skin.py
# The look follows the VST's: charcoal panels, warm white text, terracotta and teal, the Michroma title,
# a dark wooden neck. Everything is drawn at 2 pixels per layout unit (the layouts in grm_ui.json).
# Needs Pillow (pip install pillow).
import math
import os
import random

from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
FONTS = os.path.join(HERE, "..", "..", "assets", "fonts")
OUT = HERE
PX = 2  # pixels per layout unit

# the VST's palette (constants/theme.hpp)
OBSIDIAN = (13, 13, 14)
CHARCOAL_DARK = (20, 20, 22)
CHARCOAL = (28, 28, 30)
CHARCOAL_LIGHT = (40, 40, 43)
WARM_WHITE = (232, 230, 225)
MEDIUM_GREY = (154, 154, 158)
DARK_GREY = (85, 85, 90)
TERRACOTTA = (217, 104, 80)
TERRACOTTA_DARK = (160, 72, 64)
TEAL = (77, 163, 179)
GOLD = (217, 165, 78)

NUM_FRETS = 20
NECK_START, NECK_END = 0.035, 0.995  # the nut and the neck's end, as shares of the neck image's width


def fret_x(f):
    """where fret wire f is (0: the nut), as a share of the neck's width: the plugin uses the same"""
    span = 1 - 2 ** (-NUM_FRETS / 12)
    return NECK_START + (NECK_END - NECK_START) * (1 - 2 ** (-f / 12)) / span


def font(name, size):
    return ImageFont.truetype(os.path.join(FONTS, name), size)


def noise(img, amount, seed):
    rnd = random.Random(seed)
    px = img.load()
    for y in range(img.height):
        for x in range(img.width):
            r, g, b, a = px[x, y]
            n = rnd.randint(-amount, amount)
            px[x, y] = (max(0, min(255, r + n)), max(0, min(255, g + n)), max(0, min(255, b + n)), a)


def rounded(draw, box, r, fill=None, outline=None, width=1):
    draw.rounded_rectangle([round(v * PX) for v in box], radius=r * PX, fill=fill, outline=outline, width=width)


def background(name, w, h, panels, title_at, subtitle=True):
    """a layout's background: charcoal, a darker sidebar, the panels' wells, the title"""
    img = Image.new("RGBA", (w * PX, h * PX), CHARCOAL_DARK + (255,))
    d = ImageDraw.Draw(img)
    # a soft light from the top
    for y in range(h * PX):
        k = 1 - y / (h * PX)
        c = tuple(int(v + 7 * k) for v in CHARCOAL_DARK)
        d.line([(0, y), (w * PX, y)], fill=c + (255,))
    noise(img, 3, hash(name) & 0xFFFF)
    d = ImageDraw.Draw(img)
    for kind, box in panels:
        if kind == "side":
            rounded(d, box, 5, fill=OBSIDIAN + (255,), outline=(34, 34, 37, 255), width=PX)
        elif kind == "well":
            rounded(d, box, 6, fill=CHARCOAL + (255,), outline=(44, 44, 48, 255), width=PX)
        elif kind == "neckwell":
            rounded(d, box, 5, fill=(8, 8, 9, 255), outline=(50, 46, 42, 255), width=PX)
    x, y = title_at
    d.text((x * PX, y * PX), "GRM GUITAR", font=font("michroma.ttf", 9 * PX), fill=WARM_WHITE + (255,))
    if subtitle:
        d.text((x * PX, (y + 13) * PX), "from string to amp and room", font=font("noto-regular.ttf", int(5.2 * PX)), fill=MEDIUM_GREY + (255,))
    img.save(os.path.join(OUT, name + ".png"), optimize=True)


def neck():
    """the fretboard: dark rosewood, the bone nut, nickel frets, pearl dots (strings and numbers: the plugin)"""
    W, H = 1100, 230
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    wood = Image.new("RGBA", (W, H), (58, 36, 24, 255))
    grain = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(grain)
    rnd = random.Random(7)
    # grain: long dark and light streaks along the neck
    for _ in range(260):
        y = rnd.uniform(0, H)
        c = rnd.choice([(30, 18, 12), (78, 50, 34), (40, 25, 17), (88, 58, 40)])
        wobble = rnd.uniform(1.5, 5)
        pts = [(x, y + math.sin(x / rnd.uniform(60, 200) + rnd.uniform(0, 6)) * wobble) for x in range(0, W + 20, 20)]
        d.line(pts, fill=c + (rnd.randint(50, 120),), width=rnd.randint(1, 3))
    wood = Image.alpha_composite(wood, grain.filter(ImageFilter.GaussianBlur(0.9)))
    noise(wood, 3, 11)
    # the neck's shape: the board between the nut and its end, a shade along its edges
    mask = Image.new("L", (W, H), 0)
    md = ImageDraw.Draw(mask)
    x0, x1 = int(fret_x(0) * W) - 6, int(NECK_END * W)
    md.rounded_rectangle([x0, 6, x1, H - 6], radius=8, fill=255)
    shade = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    sd = ImageDraw.Draw(shade)
    for i in range(14):
        a = int(110 * (1 - i / 14))
        sd.line([(0, 6 + i), (W, 6 + i)], fill=(0, 0, 0, a))
        sd.line([(0, H - 7 - i), (W, H - 7 - i)], fill=(0, 0, 0, a))
    wood = Image.alpha_composite(wood, shade)
    img.paste(wood, (0, 0), mask)
    d = ImageDraw.Draw(img)
    # pearl dots
    mid = H / 2

    def dot(cx, cy):
        r = 9
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(226, 220, 204, 235))
        d.ellipse([cx - r + 3, cy - r + 3, cx + r - 5, cy + r - 5], fill=(244, 240, 230, 160))
    for f in (3, 5, 7, 9, 15, 17, 19):
        dot((fret_x(f - 1) + fret_x(f)) / 2 * W, mid)
    cx = (fret_x(11) + fret_x(12)) / 2 * W
    dot(cx, mid - 46)
    dot(cx, mid + 46)
    # frets: nickel wires with a highlight
    for f in range(1, NUM_FRETS):
        x = fret_x(f) * W
        d.rectangle([x - 2.5, 8, x + 2.5, H - 8], fill=(150, 150, 152, 255))
        d.line([(x - 0.5, 8), (x - 0.5, H - 8)], fill=(222, 222, 226, 255), width=2)
    # the nut: bone
    xn = fret_x(0) * W
    d.rectangle([xn - 9, 4, xn + 3, H - 4], fill=(226, 216, 190, 255))
    d.line([(xn + 3, 4), (xn + 3, H - 4)], fill=(150, 140, 118, 255), width=2)
    img.save(os.path.join(OUT, "neck.png"), optimize=True)


def knob(frames=64, size=72):
    """the knob: a dark cap in a track, its value as a terracotta arc and a warm white pointer"""
    SS = 3
    S = size * SS
    strip = Image.new("RGBA", (size, size * frames), (0, 0, 0, 0))
    a0, a1 = 135, 405  # degrees, clockwise from 3 o'clock (PIL's)
    for k in range(frames):
        t = k / (frames - 1)
        im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        c = S / 2
        ro, track = S * 0.47, S * 0.075
        box = [c - ro, c - ro, c + ro, c + ro]
        d.arc(box, a0, a1, fill=(52, 52, 56, 255), width=int(track))
        if t > 0.001:
            d.arc(box, a0, a0 + (a1 - a0) * t, fill=TERRACOTTA + (255,), width=int(track))
        # the cap: a soft radial shade
        rc = S * 0.33
        for i in range(int(rc), 0, -1):
            g = int(30 + 22 * (1 - i / rc) ** 1.5)
            d.ellipse([c - i, c - i - S * 0.01, c + i, c + i - S * 0.01], fill=(g, g, g + 2, 255))
        d.ellipse([c - rc, c - rc, c + rc, c + rc], outline=(70, 70, 74, 255), width=SS)
        ang = math.radians(a0 + (a1 - a0) * t)
        p0 = (c + math.cos(ang) * rc * 0.25, c + math.sin(ang) * rc * 0.25)
        p1 = (c + math.cos(ang) * rc * 0.92, c + math.sin(ang) * rc * 0.92)
        d.line([p0, p1], fill=WARM_WHITE + (255,), width=int(S * 0.045))
        strip.paste(im.resize((size, size), Image.LANCZOS), (0, k * size))
    strip.save(os.path.join(OUT, "knob.png"), optimize=True)


def toggle(w=88, h=44):
    """a switch: off a dark pill, on teal with its light to the right"""
    SS = 3
    strip = Image.new("RGBA", (w, h * 2), (0, 0, 0, 0))
    for k in range(2):
        im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        pad = 3 * SS
        d.rounded_rectangle([pad, pad, w * SS - pad, h * SS - pad], radius=(h * SS - 2 * pad) / 2,
                            fill=(TEAL if k else CHARCOAL_LIGHT) + (255,), outline=(60, 60, 64, 255) if not k else (110, 190, 204, 255), width=SS)
        r = (h * SS - 2 * pad) / 2 - 3 * SS
        cx = (w * SS - pad - r - 3 * SS) if k else (pad + r + 3 * SS)
        cy = h * SS / 2
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(WARM_WHITE if k else MEDIUM_GREY) + (255,))
        strip.paste(im.resize((w, h), Image.LANCZOS), (0, k * h))
    strip.save(os.path.join(OUT, "toggle.png"), optimize=True)


def tab(w=180, h=40):
    """a page's tab: off charcoal, on teal (the VST's side tabs); 9-sliced (12 px borders)"""
    strip = Image.new("RGBA", (w, h * 2), (0, 0, 0, 0))
    d = ImageDraw.Draw(strip)
    d.rounded_rectangle([1, 1, w - 2, h - 2], radius=8, fill=(30, 30, 33, 255), outline=(48, 48, 52, 255), width=2)
    d.rounded_rectangle([1, h + 1, w - 2, 2 * h - 2], radius=8, fill=TEAL + (255,), outline=(120, 196, 210, 255), width=2)
    strip.save(os.path.join(OUT, "tab.png"), optimize=True)


if __name__ == "__main__":
    # the wide layout (380 x 230: the panel upright), the tall one (350 x 260: the phone sideways)
    background("bg_wide", 380, 230,
               [("side", (2, 2, 96, 228)), ("neckwell", (100, 4, 376, 70)), ("well", (100, 94, 376, 227))],
               (8, 8))
    background("bg_tall", 350, 260,
               [("neckwell", (2, 26, 348, 94)), ("side", (2, 97, 84, 258)), ("well", (88, 97, 348, 258))],
               (6, 4), subtitle=False)
    neck()
    knob()
    toggle()
    tab()
    print("skin images written to", OUT)
