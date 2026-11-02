#!/usr/bin/env python3
"""
make_release.py - Package a build for the flashing station.

Run on the development machine after `idf.py build`:

    python3 tools/make_release.py                      # uses ./build
    python3 tools/make_release.py --build-dir /path/to/build --units tools/unidades_prueba.csv

Produces release/columna-<version>/ and a .zip of it, containing everything
the flashing station needs and nothing it doesn't (no ESP-IDF required there):

    firmware/        bootloader, partition table, OTA data, app, frames image,
                     manifest.json (offsets)
    flash_unit.py, test_boot_cycles.py, test_installation.py, requirements.txt
    unidades.csv     the units to flash (from --units)
    GUIA_GRABACION_Y_PRUEBAS.md

Offsets for the bootloader/partition table/otadata/app come from the
build's flasher_args.json; frames_0 and identity come from partitions.csv.
"""

import argparse
import csv
import json
import os
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOLS = os.path.join(ROOT, "tools")


def partition_offsets() -> dict:
    out = {}
    with open(os.path.join(ROOT, "partitions.csv")) as f:
        for row in csv.reader(line for line in f if line.strip() and not line.startswith("#")):
            cells = [c.strip() for c in row]
            if len(cells) >= 4:
                out[cells[0]] = cells[3]
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build-dir", default=os.path.join(ROOT, "build"))
    ap.add_argument("--units", default=os.path.join(TOOLS, "unidades_prueba.csv"))
    ap.add_argument("--frames", default=os.path.join(TOOLS, "frames_blob.bin"))
    ap.add_argument("--out", default=os.path.join(ROOT, "release"))
    args = ap.parse_args()

    with open(os.path.join(ROOT, "version.txt")) as f:
        version = f.read().strip()
    flasher = os.path.join(args.build_dir, "flasher_args.json")
    if not os.path.exists(flasher):
        print(f"No {flasher}: run `idf.py build` first (or pass --build-dir).")
        return 1
    if not os.path.exists(args.frames):
        print(f"No {args.frames}: run tools/build_frames_blob.py first.")
        return 1

    with open(flasher) as f:
        flash_files = json.load(f)["flash_files"]
    parts = partition_offsets()

    dest = os.path.join(args.out, f"columna-{version}")
    fw = os.path.join(dest, "firmware")
    if os.path.exists(dest):
        shutil.rmtree(dest)
    os.makedirs(fw)

    images = []
    for offset, rel in sorted(flash_files.items(), key=lambda kv: int(kv[0], 16)):
        name = os.path.basename(rel)
        shutil.copy(os.path.join(args.build_dir, rel), os.path.join(fw, name))
        images.append([offset, name])
    shutil.copy(args.frames, os.path.join(fw, "frames_blob.bin"))
    images.append([parts["frames_0"], "frames_blob.bin"])

    manifest = {"version": version, "images": images, "identity_offset": parts["identity"]}
    with open(os.path.join(fw, "manifest.json"), "w") as f:
        json.dump(manifest, f, indent=2)

    for name in ("flash_unit.py", "test_boot_cycles.py", "test_installation.py", "requirements.txt"):
        shutil.copy(os.path.join(TOOLS, name), os.path.join(dest, name))
    shutil.copy(args.units, os.path.join(dest, "unidades.csv"))
    shutil.copy(os.path.join(ROOT, "docs", "GUIA_GRABACION_Y_PRUEBAS.md"), dest)

    archive = shutil.make_archive(dest, "zip", args.out, os.path.basename(dest))
    print(f"Release {version}:")
    for offset, name in images:
        print(f"  {offset:>9}  {name}")
    print(f"  {parts['identity']:>9}  identity (generated per unit by flash_unit.py)")
    print(f"\nFolder: {dest}\nZip:    {archive}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
