#!/usr/bin/env python3
"""The logo (src/ui/fonts/logo_pixels.h): Castlevania in bevelled violet
letters on its red plate, drawn here as polygons after the forms of the game's
title screen; "Frank" and "Symphony of the Night" in blackletter
(UnifrakturMaguntia, SIL OFL 1.1), silver to violet.

A pixel is 0 clear, 1 black, or 2 + 8 * ramp + tone (ramp 0 the violet, 1 the
plate, 2 the silver; tone 0..7 dark to light). src/ui/castlelogo.c colours them.

    python3 tools/mklogo.py [preview.png]        (numpy, scipy, Pillow)

Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
SPDX-License-Identifier: AGPL-3.0-or-later
"""
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy import ndimage

SS = 4
HERE = os.path.dirname(os.path.abspath(__file__))
C = [(283, 22), (300, 55), (292, 88), (300, 104), (345, 112), (374, 150), (370, 222), (325, 208), (318, 130), (290, 118),
     (262, 118), (250, 128), (250, 612), (265, 622), (300, 622), (316, 605), (318, 522), (370, 502), (368, 590), (340, 625),
     (300, 634), (292, 655), (298, 700), (282, 748), (262, 695), (272, 660), (262, 634), (215, 628), (190, 598), (190, 148),
     (215, 112), (255, 112), (266, 95), (275, 66), (262, 55)]
C_SHORT = [(215, 112), (345, 112), (374, 150), (370, 240), (318, 226), (316, 142), (296, 134), (262, 134), (254, 144), (254, 596),
           (265, 608), (300, 608), (316, 596), (318, 504), (370, 490), (370, 590), (340, 628), (215, 628), (190, 598), (190, 148)]
A = ([(306, 332), (306, 300), (325, 278), (370, 278), (390, 298), (390, 440), (384, 466), (364, 450), (350, 464), (316, 464),
      (300, 446), (300, 385), (318, 366), (350, 350), (350, 312), (342, 304), (336, 310), (336, 328)],
     [(350, 376), (338, 386), (334, 398), (334, 432), (341, 440), (350, 428)])
S = [(440, 278), (490, 278), (506, 292), (500, 332), (476, 326), (472, 306), (452, 306), (446, 314), (452, 336), (506, 366), (524, 394),
     (524, 436), (500, 464), (436, 464), (408, 440), (406, 418), (440, 402), (446, 432), (474, 438), (484, 424), (478, 398),
     (424, 368), (408, 342), (408, 304)]
T = [(564, 244), (564, 276), (581, 280), (578, 306), (564, 306), (564, 428), (582, 444), (580, 464), (546, 464), (532, 450),
     (532, 306), (512, 306), (516, 284), (532, 276), (532, 262)]
LL = [(636, 244), (636, 464), (594, 464), (594, 268)]
E = ([(668, 278), (724, 278), (738, 294), (738, 352), (724, 366), (686, 366), (686, 428), (694, 438), (704, 432), (704, 404),
      (742, 418), (740, 446), (722, 464), (668, 464), (652, 446), (652, 298)],
     [(686, 310), (694, 302), (704, 310), (704, 338), (686, 344)])
V = [(787, 272), (815, 410), (836, 252), (870, 232), (822, 540), (810, 606), (796, 520), (755, 296)]
N = [(985, 296), (1014, 278), (1019, 298), (1034, 278), (1060, 278), (1074, 296), (1074, 464), (1036, 464), (1036, 318),
     (1028, 308), (1019, 320), (1019, 464), (985, 464)]
I = [(1096, 278), (1138, 278), (1138, 464), (1096, 464)]
DOT = [(1118, 212), (1147, 238), (1118, 264), (1089, 238)]
PLATE = [(172, 192), (1250, 192), (1284, 262), (1268, 290), (1280, 320), (1310, 336), (1345, 344), (1362, 326), (1396, 366),
         (1362, 396), (1310, 386), (1284, 408), (1270, 440), (1284, 492), (1248, 530), (170, 530), (142, 498), (152, 440),
         (136, 402), (104, 384), (66, 394), (34, 364), (66, 328), (110, 342), (138, 318), (152, 288), (142, 262)]


def bevel(m, soft, flat):
    """0..1: the facets of a cut edge `flat` pixels wide, lit from the top left, 0.5 on the flat top"""
    dist = np.minimum(ndimage.distance_transform_edt(m), flat)
    h = ndimage.gaussian_filter(dist, soft)
    gy, gx = np.gradient(h)
    n = np.hypot(gx, gy) + 1e-6
    return (gx * 0.62 + gy * 0.78) / n * np.clip(n * 1.3, 0, 1)


def down(a, H, W):
    return a.reshape(H, SS, W, SS).mean(axis=(1, 3))


def castle(scale, short, out):
    y0, y1 = (100, 640) if short else (10, 760)
    W, H = round(1430 * scale) + 2 * out, round((y1 - y0) * scale) + 2 * out
    at = lambda p, dx=0: (((p[0] + dx) * scale + out) * SS, ((p[1] - y0) * scale + out) * SS)

    def mask(polys):
        im = Image.new("L", (W * SS, H * SS))
        d = ImageDraw.Draw(im)
        for poly, holes, dx in polys:
            d.polygon([at(p, dx) for p in poly], fill=255)
            for h in holes:
                d.polygon([at(p, dx) for p in h], fill=0)
        return np.array(im) > 127
    plate = mask([(PLATE, [], 0)])
    text = mask([(C_SHORT if short else C, [], 0), (A[0], [A[1]], 0), (S, [], 0), (T, [], 0), (LL, [], 0), (E[0], [E[1]], 0), (V, [], 0),
                 (A[0], [A[1]], 570), (N, [], 0), (I, [], 0), (DOT, [], 0), (A[0], [A[1]], 852)])
    if short:
        text = ndimage.binary_dilation(text, iterations=1)
    k = scale * SS
    lit = bevel(text, max(0.6, 2.2 * k), 13 * k)
    tv = np.where(lit > 0, 0.36 + 0.64 * lit, 0.36 + 0.36 * lit)
    # the plate: flat red, orange heat at its ends and along the cut edge
    edge = ndimage.distance_transform_edt(plate) / k
    xs = np.arange(W * SS)[None, :] / k
    ends = np.clip(1 - np.minimum(xs - 34, 1396 - xs) / 190, 0, 1)
    glow = np.clip(1 - edge / 34, 0, 1) * (0.35 + 0.65 * ends)
    pv = 0.42 + 0.58 * glow - 0.42 * np.clip(1 - edge / 9, 0, 1)
    pv = np.where(bevel(plate, 2 * k, 20 * k) < -0.3, pv - 0.2 * np.clip(1 - edge / 24, 0, 1), pv)
    # the letters' shadow on it
    sh = np.roll(np.roll(text, round(7 * k), 0), round(7 * k), 1) & plate & ~text
    pv = np.where(sh, 0.12, pv)
    a = np.zeros((H, W), int)
    ct, cp = down(text.astype(float), H, W), down(plate.astype(float), H, W)
    solid = (ct + cp) > 0.4
    a[ndimage.distance_transform_edt(~solid) <= out - 0.2] = 1
    q = lambda v: np.clip(np.round(v * 7), 0, 7).astype(int)
    val = down(np.where(plate, pv, 0), H, W) / np.maximum(cp, 1e-6)
    a = np.where(cp >= 0.5, 2 + 8 + q(val), a)
    val = down(np.where(text, tv, 0), H, W) / np.maximum(ct, 1e-6)
    return np.where(ct >= (0.4 if short else 0.5), 2 + q(val), a)


# the font's k reads as an f: its l for the stem, with an arm and a leg cut
# with the same broad pen (thousandths of the type size, from the l's stem
# at the baseline, y down)
ARM = [(-10, -262), (70, -345), (128, -420), (150, -450), (178, -412), (250, -372), (212, -318), (165, -345), (112, -276), (40, -205)]
LEG = [(38, -262), (92, -292), (176, -196), (190, -112), (212, -72), (268, -92), (276, -78), (196, 14), (136, -44), (112, -140)]


def script(s, px, out):
    f = ImageFont.truetype(os.path.join(HERE, "../fonts/UnifrakturMaguntia-Book.ttf"), px * SS)
    k = s.endswith("k")
    s = s[:-1] + "l" if k else s
    x0, y0, x1, y1 = f.getbbox(s)
    em = px * SS / 1000
    stem = f.getlength(s) - f.getlength("l") + 175 * em   # the stem's right edge
    if k:
        x1 = max(x1, int(stem + 285 * em))
    W, H = (x1 - x0) // SS + 2 * out + 2, (y1 - y0) // SS + 2 * out + 2
    im = Image.new("L", (W * SS, H * SS))
    ImageDraw.Draw(im).text((out * SS - x0, out * SS - y0), s, font=f, fill=255)
    if k:
        base = f.getmetrics()[0]
        for poly in (ARM, LEG):
            ImageDraw.Draw(im).polygon([(out * SS - x0 + stem + x * em, out * SS - y0 + base + y * em) for x, y in poly], fill=255)
    cov = down((np.array(im) > 127).astype(float), H, W)
    a = np.where(ndimage.distance_transform_edt(cov < 0.42) <= out - 0.2, 1, 0)
    rows = np.where((cov > 0.42).any(axis=1))[0]
    t = np.clip((np.arange(H) - rows[0]) / max(1, rows[-1] - rows[0]), 0, 1)[:, None]
    tone = np.clip(np.round((1 - 0.75 * t ** 1.4) * 7 * np.clip(cov * 1.25, 0.55, 1)), 0, 7).astype(int)
    return np.where(cov > 0.42, 2 + 16 + tone, a)


def main():
    out = ["/* Made by tools/mklogo.py: 0 clear, 1 black, 2 + 8 * ramp + tone */",
           "/* SPDX-License-Identifier: AGPL-3.0-or-later */", "#pragma once", "#include <stdint.h>", ""]
    pics = [("castle_big", castle(0.315, False, 2)), ("frank_big", script("Frank", 50, 2)),
            ("night_big", script("Symphony of the Night", 34, 2)),
            ("castle_small", castle(0.0815, True, 1)), ("frank_small", script("Frank", 30, 1)),
            ("night_small", script("Symphony of the Night", 20, 1))]
    for name, a in pics:
        h, w = a.shape
        data = a.ravel()
        out += [f"#define {name.upper()}_W {w}", f"#define {name.upper()}_H {h}", f"static const uint8_t {name}_px[{len(data)}] = {{"]
        out += ["    " + ", ".join(str(v) for v in data[i:i + 28]) + "," for i in range(0, len(data), 28)]
        out += ["};", ""]
        print(name, w, h)
    open(os.path.join(HERE, "../src/ui/fonts/logo_pixels.h"), "w").write("\n".join(out))
    if len(sys.argv) > 1:
        ramp = lambda s: [tuple(int(np.interp(i, range(len(s)), [c >> k & 255 for c in s])) for k in (16, 8, 0))
                          for i in np.linspace(0, len(s) - 1, 8)]
        pal = [(20, 22, 26), (0, 0, 0)] + ramp([0x1C1436, 0x40306C, 0x54418A, 0x8C6CC8, 0xD0B4FF]) + \
            ramp([0x4C0400, 0xB40800, 0xF00800, 0xFF4800, 0xFFA040]) + ramp([0x6C5890, 0xA894C8, 0xDCD4F0, 0xFFFFFF])
        im = Image.new("RGB", (640, 480), pal[0])
        y = 6
        for name, a in pics:
            t = Image.new("RGB", (a.shape[1], a.shape[0]))
            t.putdata([pal[v] for v in a.ravel()])
            im.paste(t, (20, y))
            y += a.shape[0] + 6
        im.resize((1280, 960), 0).save(sys.argv[1])


main()
