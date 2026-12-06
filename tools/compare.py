"""Side-by-side montage of game captures vs a reference image (e.g. example2.jpg).

usage: python compare.py out.png ref.jpg shot1.png [shot2.png ...] [--height 540]
Each image is scaled to the same height and labelled with its file name.
"""
import argparse
import os

from PIL import Image, ImageDraw


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("images", nargs="+")
    ap.add_argument("--height", type=int, default=540)
    a = ap.parse_args()
    tiles = []
    for p in a.images:
        im = Image.open(p).convert("RGB")
        im = im.resize((round(im.width * a.height / im.height), a.height), Image.LANCZOS)
        d = ImageDraw.Draw(im)
        label = os.path.basename(p)
        d.rectangle((0, 0, 8 + 7 * len(label), 18), fill=(0, 0, 0))
        d.text((4, 3), label, fill=(255, 255, 0))
        tiles.append(im)
    W = sum(t.width for t in tiles) + 8 * (len(tiles) - 1)
    out = Image.new("RGB", (W, a.height), (40, 40, 40))
    x = 0
    for t in tiles:
        out.paste(t, (x, 0))
        x += t.width + 8
    out.save(a.out)
    print("wrote", a.out, out.size)


if __name__ == "__main__":
    main()
