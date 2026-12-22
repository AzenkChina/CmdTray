"""Generate the two multi-resolution application icons.

Requires Pillow. Run from the repository root:
    python tools/make_icons.py
"""

from __future__ import annotations

from pathlib import Path

from PIL import Image, ImageDraw


ROOT = Path(__file__).resolve().parent.parent
ASSETS = ROOT / "assets"
MASTER = 1024
ICO_SIZES = [(16, 16), (20, 20), (24, 24), (32, 32), (40, 40),
             (48, 48), (64, 64), (128, 128), (256, 256)]


def scaled(value: float) -> int:
    return round(value * MASTER / 256)


def circle(draw: ImageDraw.ImageDraw, x: float, y: float, radius: float,
           fill: tuple[int, int, int, int]) -> None:
    draw.ellipse(
        (scaled(x - radius), scaled(y - radius),
         scaled(x + radius), scaled(y + radius)),
        fill=fill,
    )


def make_icon(name: str, top: tuple[int, int, int],
              bottom: tuple[int, int, int], foreground: tuple[int, int, int],
              accent: tuple[int, int, int] | None) -> Image.Image:
    # Vertical gradient for the rounded tile.
    gradient = Image.new("RGBA", (MASTER, MASTER))
    gradient_draw = ImageDraw.Draw(gradient)
    for y in range(MASTER):
        t = y / (MASTER - 1)
        color = tuple(round(top[i] + (bottom[i] - top[i]) * t) for i in range(3))
        gradient_draw.line((0, y, MASTER, y), fill=(*color, 255))

    mask = Image.new("L", (MASTER, MASTER), 0)
    ImageDraw.Draw(mask).rounded_rectangle(
        (scaled(12), scaled(12), scaled(244), scaled(244)),
        radius=scaled(54),
        fill=255,
    )

    image = Image.new("RGBA", (MASTER, MASTER), (0, 0, 0, 0))
    image.paste(gradient, (0, 0), mask)
    draw = ImageDraw.Draw(image)

    # Thin inner rim keeps the small sizes crisp on both light and dark trays.
    draw.rounded_rectangle(
        (scaled(15), scaled(15), scaled(241), scaled(241)),
        radius=scaled(51),
        outline=(255, 255, 255, 38),
        width=scaled(3),
    )

    # Terminal prompt: a rounded chevron and an underscore.
    stroke = scaled(26)
    fg = (*foreground, 255)
    chevron = [(scaled(69), scaled(73)), (scaled(124), scaled(128)),
               (scaled(69), scaled(183))]
    draw.line(chevron, fill=fg, width=stroke, joint="curve")
    for x, y in chevron:
        circle(draw, x, y, 13, fg)
    underscore = [(scaled(143), scaled(183)), (scaled(194), scaled(183))]
    draw.line(underscore, fill=fg, width=stroke)
    circle(draw, 143, 183, 13, fg)
    circle(draw, 194, 183, 13, fg)

    if accent is not None:
        # A tiny "live" lamp in the upper-right corner for the running icon.
        circle(draw, 199, 59, 15.5, (8, 65, 54, 150))
        circle(draw, 199, 59, 10.5, (*accent, 255))

    base = image.resize((256, 256), Image.Resampling.LANCZOS)
    path = ASSETS / name
    base.save(path, format="ICO", sizes=ICO_SIZES)
    return base


def main() -> None:
    ASSETS.mkdir(parents=True, exist_ok=True)

    stopped = make_icon(
        "stopped.ico",
        top=(67, 88, 120),
        bottom=(31, 45, 69),
        foreground=(239, 246, 255),
        accent=None,
    )
    running = make_icon(
        "running.ico",
        top=(22, 166, 114),
        bottom=(7, 111, 83),
        foreground=(241, 253, 247),
        accent=(190, 242, 100),
    )

    # A small visual check sheet, not embedded in the executable.
    preview = Image.new("RGBA", (680, 300), (244, 246, 249, 255))
    for row, icon in enumerate((stopped, running)):
        x = 28
        y = 20 + row * 140
        for size in (16, 24, 32, 48, 64, 128):
            tile = icon.resize((size, size), Image.Resampling.LANCZOS)
            preview.alpha_composite(tile, (x, y + (128 - size) // 2))
            x += size + 24
    preview.save(ASSETS / "icon-preview.png")

    print(f"Wrote {ASSETS / 'stopped.ico'}")
    print(f"Wrote {ASSETS / 'running.ico'}")


if __name__ == "__main__":
    main()
