#!/usr/bin/env python3
"""Convert a PNG image into a 6-color 3-bit packed C header for e-paper display."""

from __future__ import annotations

import argparse
from pathlib import Path
from PIL import Image

# 6-color palette in RGB565 — matches the e-paper display colors
PALETTE_RGB888 = [
    (255, 255, 255),  # White
    (0, 0, 0),        # Black
    (255, 0, 0),      # Red
    (0, 255, 0),      # Green
    (0, 0, 255),      # Blue
    (255, 255, 0),    # Yellow
]

PALETTE_RGB565 = [
    0xFFFF,  # White
    0x0000,  # Black
    0xF800,  # Red
    0x07E0,  # Green
    0x001F,  # Blue
    0xFFE0,  # Yellow
]


def closest_palette_index(r: int, g: int, b: int) -> int:
    best_idx = 0
    best_dist = float("inf")
    for idx, (pr, pg, pb) in enumerate(PALETTE_RGB888):
        dr = r - pr
        dg = g - pg
        db = b - pb
        dist = dr * dr + dg * dg + db * db
        if dist < best_dist:
            best_dist = dist
            best_idx = idx
    return best_idx


def floyd_steinberg(pixels: list[tuple[int, int, int]], width: int, height: int) -> list[int]:
    """Apply Floyd-Steinberg dithering, returning palette indices."""
    r = [float(p[0]) for p in pixels]
    g = [float(p[1]) for p in pixels]
    b = [float(p[2]) for p in pixels]
    indices = [0] * len(pixels)

    for y in range(height):
        for x in range(width):
            i = y * width + x
            cr = max(0, min(255, r[i]))
            cg = max(0, min(255, g[i]))
            cb = max(0, min(255, b[i]))

            idx = closest_palette_index(int(cr), int(cg), int(cb))
            indices[i] = idx

            pr, pg, pb = PALETTE_RGB888[idx]
            err_r = cr - pr
            err_g = cg - pg
            err_b = cb - pb

            if x + 1 < width:
                j = y * width + (x + 1)
                r[j] += err_r * 7 / 16
                g[j] += err_g * 7 / 16
                b[j] += err_b * 7 / 16

            if y + 1 < height:
                if x > 0:
                    j = (y + 1) * width + (x - 1)
                    r[j] += err_r * 3 / 16
                    g[j] += err_g * 3 / 16
                    b[j] += err_b * 3 / 16

                j = (y + 1) * width + x
                r[j] += err_r * 5 / 16
                g[j] += err_g * 5 / 16
                b[j] += err_b * 5 / 16

                if x + 1 < width:
                    j = (y + 1) * width + (x + 1)
                    r[j] += err_r * 1 / 16
                    g[j] += err_g * 1 / 16
                    b[j] += err_b * 1 / 16

    return indices


def pack_pixels(indices: list[int]) -> bytes:
    """Pack 3-bit indices into a byte array, LSB-first to match drawDoomSplash."""
    packed = bytearray()
    acc = 0
    bit_pos = 0
    for idx in indices:
        acc |= (idx & 0x07) << bit_pos
        bit_pos += 3
        if bit_pos >= 8:
            packed.append(acc & 0xFF)
            acc >>= 8
            bit_pos -= 8
    if bit_pos > 0:
        packed.append(acc & 0xFF)
    return bytes(packed)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path, help="Input PNG image")
    parser.add_argument("header", type=Path, help="Output C/C++ header path")
    parser.add_argument("--symbol", required=True, help="Base C symbol name, e.g. kSplashImage")
    parser.add_argument("--width", type=int, default=400, help="Target width (default: 400)")
    parser.add_argument("--height", type=int, default=600, help="Target height (default: 600)")
    parser.add_argument("--fill", action="store_true",
                        help="Scale to fill the canvas, center-cropping excess (default: fit within, pad)")
    parser.add_argument("--pad-color", type=int, default=1, choices=range(6),
                        help="Palette index for padding (0=white, 1=black, default: 1)")
    parser.add_argument("--no-dither", action="store_true",
                        help="Disable Floyd-Steinberg dithering")
    return parser.parse_args()


def main() -> None:
    args = parse_args()
    image_path = args.image
    header_path = args.header
    symbol = args.symbol
    target_w = args.width
    target_h = args.height
    pad_color = args.pad_color

    img = Image.open(image_path).convert("RGB")

    if args.fill:
        scale = max(target_w / img.width, target_h / img.height)
        scaled_w = int(img.width * scale)
        scaled_h = int(img.height * scale)
        img = img.resize((scaled_w, scaled_h), Image.LANCZOS)
        left = (scaled_w - target_w) // 2
        top = (scaled_h - target_h) // 2
        img = img.crop((left, top, left + target_w, top + target_h))
    else:
        scale = target_w / img.width
        new_h = int(img.height * scale)
        img = img.resize((target_w, new_h), Image.LANCZOS)
        canvas = Image.new("RGB", (target_w, target_h), PALETTE_RGB888[pad_color])
        y_offset = (target_h - new_h) // 2
        canvas.paste(img, (0, y_offset))
        img = canvas

    w, h = img.size
    pixels = list(img.getdata())

    if args.no_dither:
        indices = [closest_palette_index(r, g, b) for r, g, b in pixels]
    else:
        indices = floyd_steinberg(pixels, w, h)

    packed = pack_pixels(indices)

    header_path.parent.mkdir(parents=True, exist_ok=True)
    with header_path.open("w") as out:
        out.write("#pragma once\n\n")
        out.write("#include <Arduino.h>\n\n")
        out.write(f"constexpr int {symbol}Width = {target_w};\n")
        out.write(f"constexpr int {symbol}Height = {target_h};\n")
        out.write(f"constexpr size_t {symbol}PixelCount = {len(indices)};\n")
        out.write(f"constexpr size_t {symbol}PackedSize = {len(packed)};\n")
        out.write(f"const uint16_t {symbol}Palette[] PROGMEM = {{\n    ")
        out.write(", ".join(f"0x{c:04X}" for c in PALETTE_RGB565))
        out.write("\n};\n\n")
        out.write(f"const uint8_t {symbol}Packed[] PROGMEM = {{\n")
        for i, byte in enumerate(packed):
            if i % 16 == 0:
                out.write("    ")
            out.write(f"0x{byte:02X},")
            out.write("\n" if i % 16 == 15 else " ")
        if len(packed) % 16:
            out.write("\n")
        out.write("};\n")

    print(f"Embedded {image_path} -> {header_path}")
    print(f"  {target_w}x{target_h}, {len(packed)} packed bytes")
    print(f"  Dither: {'off' if args.no_dither else 'Floyd-Steinberg'}  Fill: {args.fill}")


if __name__ == "__main__":
    main()
