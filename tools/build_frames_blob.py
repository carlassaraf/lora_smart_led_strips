#!/usr/bin/env python3
"""
build_frames_blob.py - Concatenate FRAME*.BIN files into one blob matching
the "frames" partition's layout (partitions.csv), for one-time provisioning
via parttool.py.

Frame N (1-indexed) occupies bytes [(N-1)*300, N*300) of the blob/partition -
same addressing scheme frame_store.c uses at runtime.

Usage:
    cd tools
    python3 build_frames_blob.py                 # reads FRAME001.BIN..FRAME022.BIN here
    python3 build_frames_blob.py --count 30       # if you have more/fewer frames

Then flash the blob to the device's "frames" partition (no custom receiver
firmware needed - parttool.py talks directly to the ROM bootloader):

    python3 $IDF_PATH/components/partition_table/parttool.py \\
        --port /dev/cu.usbmodem2101 \\
        write_partition --partition-name=frames --input frames_blob.bin

Re-run both steps any time the source FRAME*.BIN files change.
"""

import argparse
import os
import sys

FRAME_SIZE = 300


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--count", type=int, default=22, help="number of FRAME*.BIN files (default 22)")
    parser.add_argument("--output", default="frames_blob.bin", help="output blob filename")
    args = parser.parse_args()

    script_dir = os.path.dirname(os.path.abspath(__file__))
    out_path = os.path.join(script_dir, args.output)

    with open(out_path, "wb") as out:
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
            out.write(data)
            print(f"  [{n:2d}/{args.count}] {filename} -> offset {(n - 1) * FRAME_SIZE}")

    total = args.count * FRAME_SIZE
    print(f"\nWrote {out_path} ({total} bytes).")
    print("Flash it with:")
    print(f'  python3 $IDF_PATH/components/partition_table/parttool.py --port <PORT> \\\n'
          f'      write_partition --partition-name=frames --input {args.output}')
    return 0


if __name__ == "__main__":
    sys.exit(main())
