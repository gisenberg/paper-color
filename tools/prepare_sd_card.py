#!/usr/bin/env python3
"""Stage dithered grayscale-style PaperColor album art and WAV files onto a mounted SD card."""

from __future__ import annotations

import argparse
import shutil
from pathlib import Path

from PIL import Image, ImageOps

DEFAULT_ALBUMS = [
    {
        "name": "doom-e1m1",
        "title": "Doom E1M1",
        "cover": "assets/doom_box_art.png",
        "wav": "assets/doom_e1m1-22050-8bit-mono.wav",
        "fill": False,
        "pad_color": (0, 0, 0),
    },
    {
        "name": "e1m1-style",
        "title": "E1M1 Style",
        "cover": "assets/doom_title_wide.png",
        "wav": "assets/e1m1-style-22050-8bit-mono.wav",
        "fill": False,
        "pad_color": (0, 0, 0),
    },
    {
        "name": "ragdoll",
        "title": "Ragdoll",
        "cover": "assets/ragdoll-cat-source.png",
        "wav": "assets/e1m1-style-22050-8bit-mono.wav",
        "fill": True,
        "pad_color": (255, 255, 255),
    },
]


def papercolor_png(
    source: Path,
    dest: Path,
    *,
    title: str,
    fill: bool,
    pad_color: tuple[int, int, int],
    dither: str,
    threshold: int,
    width: int = 400,
    height: int = 600,
) -> None:
    image = Image.open(source).convert("RGB")
    if fill:
        scale = max(width / image.width, height / image.height)
    else:
        scale = min(width / image.width, height / image.height)

    resized = image.resize(
        (max(1, int(image.width * scale)), max(1, int(image.height * scale))),
        Image.Resampling.LANCZOS,
    )

    canvas = Image.new("RGB", (width, height), pad_color)
    left = (width - resized.width) // 2
    top = (height - resized.height) // 2
    canvas.paste(resized, (left, top))

    gray = ImageOps.autocontrast(canvas.convert("L"))
    if dither == "floyd-steinberg":
        quantized = gray.convert("1", dither=Image.Dither.FLOYDSTEINBERG)
    else:
        quantized = gray.point(lambda px: 255 if px >= threshold else 0, "1")
    quantized = quantized.convert("RGB")

    dest.parent.mkdir(parents=True, exist_ok=True)
    quantized.save(dest)

    metadata = dest.with_name("title.txt")
    metadata.write_text(title + "\n", encoding="utf-8")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mount", type=Path, help="Mounted SD card root, such as /Volumes/NO NAME")
    parser.add_argument(
        "--repo-root",
        type=Path,
        default=Path(__file__).resolve().parents[1],
        help="Repository root. Defaults to this script's parent repo.",
    )
    parser.add_argument(
        "--dither",
        choices=("none", "floyd-steinberg"),
        default="floyd-steinberg",
        help="Monochrome conversion mode. Floyd-Steinberg gives higher quality grayscale-style art.",
    )
    parser.add_argument(
        "--threshold",
        type=int,
        default=128,
        help="Black/white threshold used when --dither=none.",
    )
    return parser.parse_args()


def main() -> None:
    args = parse_args()
    repo_root = args.repo_root.resolve()
    sd_root = args.mount.resolve()
    if not 0 <= args.threshold <= 255:
        raise SystemExit("--threshold must be between 0 and 255")

    if not sd_root.exists() or not sd_root.is_dir():
        raise SystemExit(f"SD card mount does not exist: {sd_root}")

    album_root = sd_root / "papercolor" / "albums"
    album_root.mkdir(parents=True, exist_ok=True)

    for album in DEFAULT_ALBUMS:
        dest_dir = album_root / album["name"]
        dest_dir.mkdir(parents=True, exist_ok=True)

        cover_source = repo_root / album["cover"]
        wav_source = repo_root / album["wav"]
        if not cover_source.exists():
            raise SystemExit(f"Missing cover asset: {cover_source}")
        if not wav_source.exists():
            raise SystemExit(f"Missing WAV asset: {wav_source}")

        papercolor_png(
            cover_source,
            dest_dir / "cover.png",
            title=album["title"],
            fill=album["fill"],
            pad_color=album["pad_color"],
            dither=args.dither,
            threshold=args.threshold,
        )
        shutil.copy2(wav_source, dest_dir / "track.wav")
        print(f"Staged {album['name']} -> {dest_dir}")

    print(f"Album root ready: {album_root}")


if __name__ == "__main__":
    main()
