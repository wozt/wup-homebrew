#!/usr/bin/env python3
"""The TV remote's icons (menu/remote.c) as 8-bit alpha masks: drawn at 4x with smooth strokes, scaled down, written
to menu/remote_icons.c. LVGL colours them (image recolor), so one mask serves both themes and the pressed state.

    python3 tools/mkremoteicons.py        (needs Pillow; the output is committed)"""
import math, os
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(HERE), 'app', 'remote_icons.c')
S = 4


class Pen:
    def __init__(self, size):
        self.n = size; self.im = Image.new('L', (size * S, size * S), 0); self.d = ImageDraw.Draw(self.im)
    def line(self, pts, w):
        self.d.line([(x * S, y * S) for x, y in pts], fill=255, width=round(w * S), joint='curve')
        for x, y in (pts[0], pts[-1]): self.dot(x, y, w / 2)
    def dot(self, x, y, r): self.d.ellipse([(x - r) * S, (y - r) * S, (x + r) * S, (y + r) * S], fill=255)
    def arc(self, cx, cy, r, a0, a1, w): self.d.arc([(cx - r) * S, (cy - r) * S, (cx + r) * S, (cy + r) * S], a0, a1, fill=255, width=round(w * S))
    def rr(self, x, y, w, h, r, sw): self.d.rounded_rectangle([x * S, y * S, (x + w) * S, (y + h) * S], radius=r * S, outline=255, width=round(sw * S))
    def mask(self): return self.im.resize((self.n, self.n), Image.LANCZOS)


def power(n):
    p = Pen(n); c = n / 2; s = n * 0.84
    p.arc(c, c + s * 0.05, s * 0.42, -60, 240, 2.6); p.line([(c, c - s * 0.5), (c, c - s * 0.05)], 2.6)
    return p.mask()
def plus(n):
    p = Pen(n); c = n / 2; k = n * 0.42
    p.line([(c - k, c), (c + k, c)], 2.6); p.line([(c, c - k), (c, c + k)], 2.6); return p.mask()
def minus(n):
    p = Pen(n); c = n / 2; k = n * 0.42
    p.line([(c - k, c), (c + k, c)], 2.6); return p.mask()
def chev(n, d, w=2.8):
    p = Pen(n); c = n / 2; k = n * 0.4
    pts = {'up': [(c - k, c + k / 2), (c, c - k / 2), (c + k, c + k / 2)], 'down': [(c - k, c - k / 2), (c, c + k / 2), (c + k, c - k / 2)],
           'left': [(c + k / 2, c - k), (c - k / 2, c), (c + k / 2, c + k)], 'right': [(c - k / 2, c - k), (c + k / 2, c), (c - k / 2, c + k)]}[d]
    p.line(pts, w); return p.mask()
def mute(n):
    p = Pen(n); c = n / 2; k = n * 0.42
    p.line([(c - k, c - k * 0.35), (c - k * 0.45, c - k * 0.35), (c + k * 0.1, c - k * 0.85), (c + k * 0.1, c + k * 0.85),
            (c - k * 0.45, c + k * 0.35), (c - k, c + k * 0.35), (c - k, c - k * 0.35)], 2.2)
    p.line([(c + k * 0.45, c - k * 0.35), (c + k * 1.05, c + k * 0.35)], 2.2); p.line([(c + k * 1.05, c - k * 0.35), (c + k * 0.45, c + k * 0.35)], 2.2)
    return p.mask()
def input_(n):
    p = Pen(n); c = n / 2; k = n * 0.42
    p.rr(c - k * 0.55, c - k * 0.8, k * 1.55, k * 1.6, 3, 2.2)
    p.line([(c - k * 1.05, c), (c + k * 0.25, c)], 2.2)
    p.line([(c - k * 0.15, c - k * 0.4), (c + k * 0.25, c), (c - k * 0.15, c + k * 0.4)], 2.2)
    return p.mask()
def menu(n):
    p = Pen(n); c = n / 2; k = n * 0.42
    for dy in (-0.6, 0, 0.6): p.line([(c - k, c + dy * k), (c + k, c + dy * k)], 2.2)
    return p.mask()
def home(n):
    p = Pen(n); c = n / 2; k = n * 0.44
    p.line([(c - k, c - k * 0.05), (c, c - k * 0.9), (c + k, c - k * 0.05)], 2.2)
    p.line([(c - k * 0.7, c - k * 0.25), (c - k * 0.7, c + k * 0.8), (c + k * 0.7, c + k * 0.8), (c + k * 0.7, c - k * 0.25)], 2.2)
    return p.mask()
def back(n):
    p = Pen(n); c = n / 2; k = n * 0.44
    p.arc(c + k * 0.1, c + k * 0.15, k * 0.75, 270, 450, 2.2)
    p.line([(c + k * 0.1, c - k * 0.6), (c - k * 0.75, c - k * 0.6)], 2.2)
    p.line([(c - k * 0.35, c - k * 1.0), (c - k * 0.75, c - k * 0.6), (c - k * 0.35, c - k * 0.2)], 2.2)
    return p.mask()
def tv(n):
    p = Pen(n); c = n / 2; k = n * 0.46
    p.rr(c - k, c - k * 0.72, k * 2, k * 1.24, 2.5, 1.8)
    p.line([(c - k * 0.35, c + k * 0.75), (c + k * 0.35, c + k * 0.75)], 1.8)
    return p.mask()
def close(n):
    p = Pen(n); c = n / 2; k = n * 0.32
    p.line([(c - k, c - k), (c + k, c + k)], 2.4); p.line([(c + k, c - k), (c - k, c + k)], 2.4); return p.mask()
def check(n):
    p = Pen(n); c = n / 2; k = n * 0.4
    p.line([(c - k, c), (c - k * 0.25, c + k * 0.7), (c + k, c - k * 0.65)], 2.6); return p.mask()

ICONS = [('power', power(32)), ('plus', plus(24)), ('minus', minus(24)), ('chev_up', chev(24, 'up')), ('chev_down', chev(24, 'down')),
         ('chev_left', chev(24, 'left')), ('chev_right', chev(24, 'right')), ('mute', mute(22)), ('input', input_(22)), ('menu', menu(22)),
         ('home', home(18)), ('back', back(18)), ('tv', tv(16)), ('tv_tile', tv(34)), ('check_small', check(14)), ('small_down', chev(12, 'down', 2.0)),
         ('close', close(20)), ('back_title', chev(18, 'left', 2.6))]

out = ['/* The TV remote\'s icons: 8-bit alpha masks, coloured by LVGL (image recolor). tools/mkremoteicons.py made it. */',
       '#include "remote_icons.h"', '']
hdr = ['#pragma once', '#include "wup_lvgl.h"', '']
for name, im in ICONS:
    px = im.tobytes()
    out.append('static const uint8_t %s_px[%d] = {' % (name, len(px)))
    for i in range(0, len(px), 24): out.append('    ' + ','.join('%d' % b for b in px[i:i + 24]) + ',')
    out.append('};')
    out.append('const lv_image_dsc_t ri_%s = { .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A8, .w = %d, .h = %d, .stride = %d },'
               ' .data_size = %d, .data = %s_px };' % (name, im.width, im.height, im.width, len(px), name))
    hdr.append('extern const lv_image_dsc_t ri_%s;' % name)
open(OUT, 'w').write('\n'.join(out) + '\n')
open(OUT.replace('.c', '.h'), 'w').write('\n'.join(hdr) + '\n')
print('%s: %d icons' % (os.path.relpath(OUT), len(ICONS)))
