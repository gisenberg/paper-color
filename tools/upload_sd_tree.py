#!/usr/bin/env python3
"""Upload files to the PaperColor SD card over USB serial."""

from __future__ import annotations

import argparse
import time
from pathlib import Path, PurePosixPath

import serial


def read_line(ser: serial.Serial, timeout: float) -> str:
    deadline = time.monotonic() + timeout
    buf = bytearray()
    while time.monotonic() < deadline:
        b = ser.read(1)
        if not b:
            continue
        if b == b"\n":
            return buf.decode("utf-8", errors="replace").rstrip("\r")
        buf.extend(b)
    raise TimeoutError("timed out waiting for device response")


def wait_for_prefix(ser: serial.Serial, prefix: str, timeout: float) -> str:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = read_line(ser, max(0.1, deadline - time.monotonic()))
        if line:
            print(f"< {line}")
        if line.startswith(prefix):
            return line
        if line.startswith("PAPERERR"):
            raise RuntimeError(line)
    raise TimeoutError(f"timed out waiting for {prefix}")


def ping(ser: serial.Serial) -> str:
    for _ in range(10):
        ser.reset_input_buffer()
        ser.write(b"PAPERPING\n")
        ser.flush()
        try:
            return wait_for_prefix(ser, "PAPERPONG", 1.0)
        except TimeoutError:
            time.sleep(0.5)
    raise TimeoutError("PaperColor did not respond to PAPERPING")


def drain_serial(ser: serial.Serial, seconds: float = 2.0) -> None:
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        line = ser.readline()
        if line:
            print(f"< {line.decode('utf-8', errors='replace').rstrip()}")
            deadline = time.monotonic() + 0.2
        else:
            time.sleep(0.05)
    ser.reset_input_buffer()


def safe_posix(path: PurePosixPath) -> str:
    text = "/" + str(path).lstrip("/")
    if ".." in text.split("/"):
        raise ValueError(f"unsafe destination path: {text}")
    return text


def iter_files(source: Path) -> list[Path]:
    if source.is_file():
        return [source]
    return sorted(p for p in source.rglob("*") if p.is_file())


def upload_file(ser: serial.Serial, source: Path, dest: str, chunk_size: int, chunk_delay: float) -> None:
    size = source.stat().st_size
    print(f"> {source} -> {dest} ({size} bytes)")
    ser.write(f"PAPERPUT {dest} {size}\n".encode("utf-8"))
    ser.flush()
    wait_for_prefix(ser, "PAPERREADY", 60.0)

    with source.open("rb") as f:
        sent = 0
        while True:
            chunk = f.read(chunk_size)
            if not chunk:
                break
            ser.write(chunk)
            sent += len(chunk)
            if chunk_delay > 0:
                time.sleep(chunk_delay)
            if sent % (256 * 1024) < len(chunk):
                print(f"  sent {sent}/{size}")
        ser.flush()

    wait_for_prefix(ser, "PAPEROK", max(30.0, size / 12000.0))


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="File or directory to upload")
    parser.add_argument(
        "--dest",
        default="/",
        help="Destination path on SD. For directories, this is the root prefix.",
    )
    parser.add_argument("--port", default="/dev/cu.usbmodem1101", help="USB serial port")
    parser.add_argument("--baud", type=int, default=115200, help="Serial baud rate")
    parser.add_argument("--chunk-size", type=int, default=4096, help="Write chunk size")
    parser.add_argument(
        "--chunk-delay",
        type=float,
        default=0.03,
        help="Delay in seconds after each serial write chunk. Prevents ESP32 receive overruns.",
    )
    parser.add_argument("--no-rescan", action="store_true", help="Do not ask firmware to rescan albums after upload")
    parser.add_argument(
        "--format-if-needed",
        action="store_true",
        help="Format the SD card on-device if firmware reports sd=0. This erases the card.",
    )
    parser.add_argument(
        "--force-format",
        action="store_true",
        help="Always format the SD card on-device before uploading. This erases the card.",
    )
    return parser.parse_args()


def main() -> None:
    args = parse_args()
    source = args.source.resolve()
    if not source.exists():
        raise SystemExit(f"source does not exist: {source}")

    dest_prefix = PurePosixPath(args.dest)
    files = iter_files(source)
    if not files:
        raise SystemExit(f"no files to upload: {source}")

    with serial.Serial(args.port, args.baud, timeout=0.2, write_timeout=10) as ser:
        time.sleep(1.0)
        pong = ping(ser)
        drain_serial(ser)
        if args.force_format or "sd=0" in pong:
            if not args.format_if_needed:
                if args.force_format:
                    print("> PAPERFORMAT")
                    ser.write(b"PAPERFORMAT\n")
                    ser.flush()
                    wait_for_prefix(ser, "PAPERREADY format", 5.0)
                    wait_for_prefix(ser, "PAPEROK format", 60.0)
                    pong = ping(ser)
                    drain_serial(ser)
                else:
                    raise SystemExit(
                        "device reports sd=0. The card is not mounted; format it as FAT32 or rerun with --format-if-needed."
                    )
            elif "sd=0" in pong:
                print("> PAPERFORMAT")
                ser.write(b"PAPERFORMAT\n")
                ser.flush()
                wait_for_prefix(ser, "PAPERREADY format", 5.0)
                wait_for_prefix(ser, "PAPEROK format", 60.0)
                pong = ping(ser)
                drain_serial(ser)

        if "sd=0" in pong:
            if not args.format_if_needed and not args.force_format:
                raise SystemExit(
                    "device reports sd=0. The card is not mounted; format it as FAT32 or rerun with --format-if-needed."
                )
            raise SystemExit("device still reports sd=0 after format")

        for path in files:
            if source.is_file():
                dest = safe_posix(dest_prefix)
            else:
                rel = path.relative_to(source)
                dest = safe_posix(dest_prefix / rel.as_posix())
            upload_file(ser, path, dest, args.chunk_size, args.chunk_delay)

        if not args.no_rescan:
            print("> PAPERSCAN")
            ser.write(b"PAPERSCAN\n")
            ser.flush()
            wait_for_prefix(ser, "PAPEROK scan", 20.0)


if __name__ == "__main__":
    main()
