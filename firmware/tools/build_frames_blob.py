#!/usr/bin/env python3
"""
build_frames_blob.py - Build a frames image from FRAME*.BIN files.

The image is what goes into a "frames_0"/"frames_1" partition
(partitions.csv): a 32-byte header followed by the frames packed back to
back. Frame N (1-indexed) starts at 32 + (N-1)*300. The header lets the
firmware check the image (magic, frame count, content version, CRC-32), see
components/frame_partition/include/frame_partition.h.

Usage:
    cd tools
    python3 build_frames_blob.py                       # FRAME001..FRAME023, version 1
    python3 build_frames_blob.py --count 30 --version 2

The flashing script (flash_unit.py) writes the image to frames_0 at 0x320000.
Bump --version every time the frame content changes: units report it, and
over-the-air frames updates use it to know which image is newer.
"""

import argparse
import os
import struct
import sys
import zlib

FRAME_SIZE = 300
HEADER_SIZE = 32
MAGIC = 0x534D5246  # "FRMS"
FORMAT = 1


def build_image(frames: bytes, count: int, version: int) -> bytes:
    crc = zlib.crc32(frames) & 0xFFFFFFFF
    header = struct.pack("<IHHHHII12x", MAGIC, FORMAT, FRAME_SIZE, count, 0, version, crc)
    assert len(header) == HEADER_SIZE
    return header + frames


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--count", type=int, default=23, help="number of FRAME*.BIN files (default 23)")
    parser.add_argument("--version", type=int, default=1, help="frames content version (default 1)")
    parser.add_argument("--output", default="frames_blob.bin", help="output image filename")
    args = parser.parse_args()

    script_dir = os.path.dirname(os.path.abspath(__file__))
    out_path = os.path.join(script_dir, args.output)

    frames = bytearray()
    for n in range(1, args.count + 1):
        filename = f"FRAME{n:03d}.BIN"
        filepath = os.path.join(script_dir, filename)
        if not os.path.exists(filepath):
            print(f"ERROR: {filename} not found in {script_dir}")
            return 1
        with open(filepath, "rb") as f:
            data = f.read()
        if len(data) != FRAME_SIZE:
            print(f"ERROR: {filename} is {len(data)} bytes, expected {FRAME_SIZE}")
            return 1
        frames += data

    image = build_image(bytes(frames), args.count, args.version)
    with open(out_path, "wb") as out:
        out.write(image)
    print(f"Wrote {out_path}: {args.count} frames, version {args.version}, "
          f"crc32 {zlib.crc32(frames) & 0xFFFFFFFF:08x}, {len(image)} bytes.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
