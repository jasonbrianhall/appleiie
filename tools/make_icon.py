#!/usr/bin/env python3
"""Draws res/icon.png and res/icon.ico: a beige 1980s computer whose green
screen shows a BASIC prompt. Original artwork for this project."""
from PIL import Image, ImageDraw

S = 1024  # drawn large, scaled down for each icon size


def draw():
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    beige, shade, dark = (226, 214, 184), (190, 176, 143), (120, 108, 84)
    # monitor body
    d.rounded_rectangle((120, 70, 904, 640), radius=60, fill=beige, outline=dark, width=14)
    # screen bezel and glass
    d.rounded_rectangle((200, 140, 824, 560), radius=40, fill=(40, 38, 34))
    d.rounded_rectangle((235, 172, 789, 528), radius=28, fill=(6, 22, 8))
    # prompt "]" and cursor block, pixel style
    g = (60, 255, 90)
    px = 40
    x0, y0 = 300, 250
    for (cx, cy) in [(0, 0), (1, 0), (2, 0), (2, 1), (2, 2), (2, 3), (2, 4), (0, 4), (1, 4)]:
        d.rectangle((x0 + cx * px, y0 + cy * px, x0 + cx * px + px - 4, y0 + cy * px + px - 4), fill=g)
    d.rectangle((x0 + 4 * px, y0, x0 + 7 * px - 4, y0 + 5 * px - 4), fill=g)
    # keyboard base
    d.polygon([(70, 700), (954, 700), (1004, 930), (20, 930)], fill=beige, outline=dark)
    d.line([(70, 700), (954, 700)], fill=dark, width=14)
    for row in range(3):
        y = 735 + row * 62
        inset = 20 * (2 - row)
        for k in range(12):
            x = 120 + inset + k * 66
            d.rounded_rectangle((x, y, x + 52, y + 44), radius=8, fill=shade, outline=dark, width=4)
    d.rounded_rectangle((300, 925 - 10, 724, 925 + 10), radius=8, fill=dark)
    return im


if __name__ == "__main__":
    big = draw()
    big.resize((256, 256), Image.LANCZOS).save("res/icon.png")
    big.save("res/icon.ico", sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
    print("wrote res/icon.png, res/icon.ico")
