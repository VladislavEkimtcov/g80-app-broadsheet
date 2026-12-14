#!/usr/bin/env python3
"""Broadsheet launcher icon: crisp folded broadsheet newspaper, white line art on transparent 140x140 PNG.

    python3 apps/broadsheet/make_icon.py <out.png>

Drawn with Pillow at 4x and downsampled (anti-aliasing). Deterministic output.
"""
import sys
from PIL import Image, ImageDraw

SIZE = 140
SS = 4
S = SIZE * SS
LINE = 5 * SS
WHITE = (255, 255, 255, 255)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else 'icon.png'
    img = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)

    # Outer front page + right folded flap
    fx0, fy0 = int(S * 0.14), int(S * 0.16)
    fx1, fy1 = int(S * 0.78), int(S * 0.84)
    rx1, ry0 = int(S * 0.88), int(S * 0.24)
    r = 6 * SS

    # Back folded sheet
    d.rounded_rectangle([fx1 - LINE, ry0, rx1, fy1], radius=r, outline=WHITE, width=LINE)
    # Front sheet (opaque mask inside so back edge is crisp, then white outline)
    d.rounded_rectangle([fx0, fy0, fx1, fy1], radius=r, fill=(0, 0, 0, 0), outline=WHITE, width=LINE)

    # Masthead bar
    pad = int(S * 0.06)
    mx0, mx1 = fx0 + pad, fx1 - pad
    my = fy0 + pad
    d.rectangle([mx0, my, mx1, my + int(S * 0.07)], fill=WHITE)

    # Lead photo box (left 2 cols) + headline rules (right col)
    by0 = my + int(S * 0.12)
    mid = mx0 + int((mx1 - mx0) * 0.56)
    gap = int(S * 0.04)
    bh = int(S * 0.20)
    d.rectangle([mx0, by0, mid - gap // 2, by0 + bh], outline=WHITE, width=max(2, LINE * 3 // 4))

    lx = mid + gap // 2
    lw = max(2, LINE * 3 // 4)
    for k in range(3):
        ly = by0 + k * int(S * 0.075)
        d.line([(lx, ly + lw // 2), (mx1, ly + lw // 2)], fill=WHITE, width=lw)

    # Bottom column lines
    cy0 = by0 + bh + int(S * 0.08)
    for k in range(2):
        ly = cy0 + k * int(S * 0.08)
        end_x = mx1 if k == 0 else mx0 + int((mx1 - mx0) * 0.72)
        d.line([(mx0, ly), (end_x, ly)], fill=WHITE, width=lw)

    img = img.resize((SIZE, SIZE), Image.LANCZOS)
    img.save(out, optimize=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
