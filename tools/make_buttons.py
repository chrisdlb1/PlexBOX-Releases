"""Draw the A, B, X and Y button hint pictures sharper than Microsoft's 32x32 ones.

PlexBOX draws them at 40x40 on its 1920x1080 screen. The shapes below (in
32x32 units) were fitted to Legend_A/B/X/Y.png until a 32x32 render matched them.
Needs Pillow and Windows' Segoe UI Bold. Writes assets/buttons/a.png, b.png, x.png, y.png
(40x40) and the mock-up's mockup/segoe/ms copies (64x64).

usage: python make_buttons.py
"""
import os
import pathlib
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "assets" / "buttons"
FONT = pathlib.Path(os.environ.get("WINDIR", r"C:\Windows")) / "Fonts" / "segoeuib.ttf"
SIZE = 40
SS = 16  # supersampling

# face colour; circle centre and radius; letter centre and size; shadow offset, blur and opacity
BUTTONS = {
    "A": ((108, 183, 51), {"cx": 16.25, "cy": 16.375, "r": 11.7, "lx": 16.062, "ly": 15.925, "w": 12.25, "h": 12.5, "sx": -0.15, "sy": -1, "blur": 0.625, "sa": 0.275}),
    "B": ((183, 51, 51), {"cx": 16.25, "cy": 16.375, "r": 11.7, "lx": 16.438, "ly": 16.05, "w": 9.25, "h": 12.375, "sx": 0.4, "sy": 0.2, "blur": 0.9, "sa": 0.45}),
    "X": ((35, 105, 160), {"cx": 16.25, "cy": 16.375, "r": 11.7, "lx": 16, "ly": 16.3, "w": 10.625, "h": 12.188, "sx": -0, "sy": 0.5, "blur": 0.35, "sa": 0.575}),
    "Y": ((232, 166, 2), {"cx": 16.25, "cy": 16.375, "r": 11.7, "lx": 16.062, "ly": 15.925, "w": 11.188, "h": 12.5, "sx": -0, "sy": -0, "blur": 0.775, "sa": 0.788}),
}


def draw(letter, size=SIZE):
    face, p = BUTTONS[letter]
    u = size * SS / 32.0
    full = (size * SS, size * SS)

    big = Image.new("L", (1200, 1200))
    ImageDraw.Draw(big).text((100, 50), letter, font=ImageFont.truetype(str(FONT), 800), fill=255)
    glyph = big.crop(big.getbbox()).resize((round(p["w"] * u), round(p["h"] * u)), Image.LANCZOS)

    def place(dx, dy):
        mask = Image.new("L", full)
        mask.paste(glyph, (round((p["lx"] - p["w"] / 2 + dx) * u), round((p["ly"] - p["h"] / 2 + dy) * u)))
        return mask

    image = Image.new("RGB", full, face)
    shadow = place(p["sx"], p["sy"]).filter(ImageFilter.GaussianBlur(max(0, p["blur"]) * u))
    image.paste((0, 0, 0), (0, 0), shadow.point(lambda v: int(v * min(1, max(0, p["sa"])))))
    image.paste((245, 245, 245), (0, 0), place(0, 0))
    disc = Image.new("L", full)
    ImageDraw.Draw(disc).ellipse([(p["cx"] - p["r"]) * u, (p["cy"] - p["r"]) * u,
                                  (p["cx"] + p["r"]) * u, (p["cy"] + p["r"]) * u], fill=255)
    image.putalpha(disc)
    small = image.convert("RGBa").resize((size, size), Image.BOX).convert("RGBA")
    # keep the face colour in clear pixels, so the console's filtering leaves no dark fringe
    clear = Image.new("RGBA", small.size, face + (0,))
    return Image.composite(small, clear, small.getchannel("A").point(lambda a: 255 if a else 0))


def build(size=SIZE, out=OUT):
    out.mkdir(parents=True, exist_ok=True)
    for letter in BUTTONS:
        target = out / (letter.lower() + ".png")
        draw(letter, size).save(target)
        print("%-16s %7d bytes (drawn %dx%d)" % (target.name, target.stat().st_size, size, size))


if __name__ == "__main__":
    build()
    build(64, ROOT / "mockup" / "segoe" / "ms")
