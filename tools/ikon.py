"""Membuat src/app.ico: dua frame asli (putih) dan frame buatan di antaranya (kuning). python tools/ikon.py"""
from pathlib import Path

from PIL import Image, ImageDraw


def draw(size):
    k = 8  # digambar besar lalu diperkecil supaya tepinya halus
    n = size * k
    i = Image.new("RGBA", (n, n))
    d = ImageDraw.Draw(i)
    d.rounded_rectangle((0, 0, n - 1, n - 1), n * .22, (30, 33, 39, 255))
    wide, thin = (.13, .07) if size > 24 else (.16, .11)
    between = 3 if size > 24 else 1  # di ukuran kecil garis tipisnya menyatu
    left, right = .17, .83
    for x in (left, right - wide):
        d.rounded_rectangle((n * x, n * .2, n * (x + wide), n * .8), n * .035, (255, 255, 255, 255))
    room = right - left - 2 * wide
    for c in range(between):
        x = left + wide + room * (c + 1) / (between + 1) - thin / 2
        d.rounded_rectangle((n * x, n * .3, n * (x + thin), n * .7), n * .025, (255, 210, 87, 255))
    return i.resize((size, size), Image.LANCZOS)


sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
all_ = [draw(s) for s in sizes]
all_[-1].save(Path(__file__).resolve().parent.parent / "src/app.ico", sizes=[(s, s) for s in sizes], append_images=all_[:-1])
