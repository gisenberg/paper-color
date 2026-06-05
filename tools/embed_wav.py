#!/usr/bin/env python3
"""Convert a WAV file into a C header for M5.Speaker.playWav()."""

from __future__ import annotations

import argparse
from pathlib import Path
import wave


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("wav", type=Path, help="Input RIFF/WAVE PCM file")
    parser.add_argument("header", type=Path, help="Output C/C++ header path")
    parser.add_argument("--symbol", required=True, help="Base C symbol name, e.g. kMusicWav")
    return parser.parse_args()


def validate_wav(path: Path) -> tuple[int, int, int, int]:
    with wave.open(str(path), "rb") as wav:
        channels = wav.getnchannels()
        sample_width = wav.getsampwidth()
        sample_rate = wav.getframerate()
        frames = wav.getnframes()

    if channels not in (1, 2):
        raise ValueError(f"{path} has {channels} channels; expected mono or stereo")
    if sample_width not in (1, 2):
        raise ValueError(f"{path} has {sample_width * 8}-bit samples; expected 8-bit or 16-bit PCM")

    return channels, sample_width, sample_rate, frames


def main() -> None:
    args = parse_args()
    wav_path = args.wav
    header_path = args.header
    symbol = args.symbol

    channels, sample_width, sample_rate, frames = validate_wav(wav_path)
    wav_bytes = wav_path.read_bytes()
    header_path.parent.mkdir(parents=True, exist_ok=True)

    with header_path.open("w") as out:
        out.write("#pragma once\n\n")
        out.write("#include <Arduino.h>\n\n")
        out.write(f"constexpr size_t {symbol}Size = {len(wav_bytes)};\n")
        out.write(f"constexpr uint32_t {symbol}SampleRate = {sample_rate};\n")
        out.write(f"constexpr uint8_t {symbol}Channels = {channels};\n")
        out.write(f"constexpr uint8_t {symbol}BitsPerSample = {sample_width * 8};\n")
        out.write(f"constexpr float {symbol}DurationSeconds = {frames / sample_rate:.3f}f;\n")
        out.write(f"const uint8_t {symbol}[] PROGMEM = {{\n")
        for index, byte in enumerate(wav_bytes):
            if index % 16 == 0:
                out.write("    ")
            out.write(f"0x{byte:02X},")
            out.write("\n" if index % 16 == 15 else " ")
        if len(wav_bytes) % 16:
            out.write("\n")
        out.write("};\n")

    print(f"Embedded {wav_path} -> {header_path}")
    print(
        f"{len(wav_bytes)} bytes, {sample_rate} Hz, "
        f"{sample_width * 8}-bit, {channels} channel(s), {frames / sample_rate:.2f}s"
    )


if __name__ == "__main__":
    main()
