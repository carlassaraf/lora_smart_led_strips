#!/usr/bin/env python3
"""
Sends FRAME001.BIN … FRAME022.BIN to the Arduino flash programmer over serial.

Requirements:
    pip install pyserial

Usage:
    python3 tools/flash_programmer.py <port> [baud]

    <port>  Serial port, e.g. /dev/ttyACM0, /dev/cu.usbmodem*, COM3
    [baud]  Optional baud rate (default 115200)

The .BIN files must be in the same directory as this script.
"""

import serial
import sys
import os
import time

FRAME_SIZE  = 300
FRAME_COUNT = 22
SYNC1       = 0xAA
SYNC2       = 0x55


def xor_checksum(frame_num: int, data: bytes) -> int:
    cs = frame_num
    for b in data:
        cs ^= b
    return cs & 0xFF


def build_packet(frame_num: int, data: bytes) -> bytes:
    length = len(data)
    header = bytes([SYNC1, SYNC2, frame_num,
                    (length >> 8) & 0xFF, length & 0xFF])
    return header + data + bytes([xor_checksum(frame_num, data)])


def read_response(ser: serial.Serial, timeout: float = 5.0) -> str:
    """Read the next non-empty, non-READY line from the AVR."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        if ser.in_waiting:
            line = ser.readline().decode("ascii", errors="replace").strip()
            if line and line != "READY":
                return line
        else:
            time.sleep(0.01)
    return ""


def send_frame(ser: serial.Serial, frame_num: int, data: bytes) -> bool:
    ser.write(build_packet(frame_num, data))
    ser.flush()
    resp = read_response(ser)
    if not resp:
        print("    timeout waiting for response")
        return False
    if resp.startswith("K:"):
        return True
    print(f"    NAK: {resp}")
    return False


def wait_for_ready(ser: serial.Serial, timeout_s: int = 30) -> bool:
    """Wait until the AVR broadcasts 'READY' (sent every 2 s while idle)."""
    print("Waiting for programmer to broadcast READY (may take a few seconds)...")
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        if ser.in_waiting:
            line = ser.readline().decode("ascii", errors="replace").strip()
            if line:
                print(f"  AVR: {line}")
            if line == "READY":
                return True
            if "ERROR" in line:
                print("AVR reported an error — aborting.")
                return False
        else:
            time.sleep(0.05)
    return False


def main() -> int:
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <port> [baud]")
        return 1

    port = sys.argv[1]
    baud = int(sys.argv[2]) if len(sys.argv) > 2 else 115200
    script_dir = os.path.dirname(os.path.abspath(__file__))

    print(f"Opening {port} at {baud} baud...")
    try:
        ser = serial.Serial(port, baud, timeout=5)
    except serial.SerialException as e:
        print(f"ERROR: {e}")
        return 1

    with ser:
        if not wait_for_ready(ser):
            print("ERROR: programmer did not signal ready in time")
            return 1

        errors = 0
        for frame_num in range(1, FRAME_COUNT + 1):
            filename = f"FRAME{frame_num:03d}.BIN"
            filepath = os.path.join(script_dir, filename)

            if not os.path.exists(filepath):
                print(f"[{frame_num:2d}/{FRAME_COUNT}] {filename}: not found, skipping")
                continue

            with open(filepath, "rb") as f:
                data = f.read()

            if len(data) != FRAME_SIZE:
                print(f"[{frame_num:2d}/{FRAME_COUNT}] {filename}: "
                      f"unexpected size {len(data)} bytes, skipping")
                continue

            sent = False
            for attempt in range(1, 4):
                if send_frame(ser, frame_num, data):
                    print(f"[{frame_num:2d}/{FRAME_COUNT}] {filename}: OK")
                    sent = True
                    break
                print(f"    retry {attempt}/3…")

            if not sent:
                print(f"[{frame_num:2d}/{FRAME_COUNT}] {filename}: FAILED")
                errors += 1

        # Drain any remaining AVR output (e.g. "=== Done ===").
        time.sleep(0.5)
        while ser.in_waiting:
            line = ser.readline().decode("ascii", errors="replace").strip()
            if line:
                print(f"  AVR: {line}")

    if errors:
        print(f"\n{errors} frame(s) failed.")
        return 1

    print("\nAll frames written successfully.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
