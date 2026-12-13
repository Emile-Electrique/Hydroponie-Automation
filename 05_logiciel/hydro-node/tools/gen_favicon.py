"""Writes web/favicon.ico (16 and 32 px) from the same geometry as web/favicon.svg.

The SVG is the source; this raster fallback exists for browsers that only ask
for /favicon.ico. Drawn at 8x and reduced, so the 16 px symbol stays a clean
MOSFET (gate, broken channel, drain, source, body tie, arrow) rather than a
blur. Run by hand after editing the SVG:

    python tools/gen_favicon.py
"""

import os

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "web", "favicon.ico")

TILE = (21, 26, 34, 255)
EDGE = (61, 139, 253, 255)
LINE = (230, 236, 243, 255)
ACCENT = (111, 182, 242, 255)


def render(px):
    k = 8 * px / 32.0  # drawing scale: 32-unit viewBox -> 8x the target size
    big = Image.new("RGBA", (8 * px, 8 * px), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    s = lambda v: v * k
    d.rounded_rectangle([s(0.5), s(0.5), s(31.5), s(31.5)], radius=s(6), fill=TILE, outline=EDGE, width=max(1, int(s(1))))
    w = max(1, int(round(s(2.4 if px >= 32 else 2.8))))

    def seg(points, color):
        d.line([(s(x), s(y)) for x, y in points], fill=color, width=w, joint="curve")

    seg([(3, 18), (9.5, 18)], LINE)
    seg([(9.5, 9), (9.5, 24)], LINE)
    for y0, y1 in ((6.5, 11.5), (15.5, 20.5), (24, 28.5)):
        seg([(13, y0), (13, y1)], ACCENT)
    seg([(13, 9), (23, 9), (23, 2.5)], LINE)
    seg([(13, 18), (23, 18), (23, 26.2)], LINE)
    seg([(13, 26.2), (23, 26.2), (23, 30)], LINE)
    d.polygon([(s(13.6), s(18)), (s(19), s(14.6)), (s(19), s(21.4))], fill=ACCENT)
    return big.resize((px, px), Image.LANCZOS)


def main():
    images = [render(16), render(32)]
    images[1].save(OUT, format="ICO", sizes=[(16, 16), (32, 32)], append_images=[images[0]])
    print("wrote", os.path.normpath(OUT), os.path.getsize(OUT), "bytes")


if __name__ == "__main__":
    main()
