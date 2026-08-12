#!/usr/bin/env python3
"""Convert a transparent RGBA image into a small RGB565/alpha sprite header."""

from __future__ import annotations

import argparse
from pathlib import Path

from PIL import Image


def rgb565(red: int, green: int, blue: int) -> int:
    r = (red * 31 + 127) // 255
    g = (green * 63 + 127) // 255
    b = (blue * 31 + 127) // 255
    return (r << 11) | (g << 5) | b


def format_values(values: list[int], per_line: int, digits: int) -> str:
    lines = []
    for offset in range(0, len(values), per_line):
        chunk = values[offset:offset + per_line]
        lines.append("    " + ", ".join(f"0x{value:0{digits}X}" for value in chunk) + ",")
    return "\n".join(lines)


def generate(source: Path, output: Path, symbol: str, width: int, height: int) -> None:
    image = Image.open(source).convert("RGBA")
    alpha = image.getchannel("A")
    bbox = alpha.getbbox()
    if bbox is None:
        raise ValueError(f"{source}: image has no visible pixels")

    # Keep a tiny transparent safety border so antialiased edges do not touch
    # the sprite's destination bounds after resizing.
    left = max(0, bbox[0] - 2)
    top = max(0, bbox[1] - 2)
    right = min(image.width, bbox[2] + 2)
    bottom = min(image.height, bbox[3] + 2)
    cropped = image.crop((left, top, right, bottom))
    resized = cropped.resize((width, height), Image.Resampling.LANCZOS)

    pixels: list[int] = []
    alphas: list[int] = []
    for red, green, blue, opaque in resized.getdata():
        pixels.append(rgb565(red, green, blue))
        alphas.append(opaque)

    guard = symbol[:1].upper() + symbol[1:]
    text = f"""#pragma once
#include <stdint.h>
#ifdef ARDUINO
#include <pgmspace.h>
#else
#ifndef PROGMEM
#define PROGMEM
#endif
#endif

namespace piano {{
constexpr uint16_t k{guard}SpriteWidth = {width};
constexpr uint16_t k{guard}SpriteHeight = {height};
static const uint16_t k{guard}SpritePixels[] PROGMEM = {{
{format_values(pixels, 12, 4)}
}};
static const uint8_t k{guard}SpriteAlpha[] PROGMEM = {{
{format_values(alphas, 24, 2)}
}};
}}  // namespace piano
"""
    output.write_text(text, encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--symbol", default="dog")
    parser.add_argument("--width", type=int, default=58)
    parser.add_argument("--height", type=int, default=56)
    args = parser.parse_args()
    generate(args.source, args.output, args.symbol, args.width, args.height)
    print(f"wrote {args.output} ({args.width}x{args.height})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
