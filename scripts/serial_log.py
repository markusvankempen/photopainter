#!/usr/bin/env python3
"""Send commands to the Literature Clock over USB serial and log the output.

Author: Markus van Kempen <Markus.van.Kempen@gmail.com>

Usage:
    python3 scripts/serial_log.py --seconds 90 about "next"
    python3 scripts/serial_log.py --seconds 600          # just listen

Close `screen` first: only one program can hold the port.
"""
import argparse
import glob
import sys
import time

import serial


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("commands", nargs="*", help="commands to send, one per argument")
    ap.add_argument("--port", help="default: first /dev/cu.usbmodem*")
    ap.add_argument("--seconds", type=float, default=60, help="how long to log")
    ap.add_argument("--gap", type=float, default=2.0, help="seconds between commands")
    args = ap.parse_args()

    port = args.port or (sorted(glob.glob("/dev/cu.usbmodem*")) or [None])[0]
    if not port:
        sys.exit("no /dev/cu.usbmodem* port found")

    ser = serial.Serial(port, 115200, timeout=0.2)
    start = time.time()
    pending = list(args.commands)
    next_send = start + 0.5

    while time.time() - start < args.seconds:
        data = ser.read(4096)
        if data:
            stamp = time.time() - start
            text = data.decode("utf-8", "replace").replace("\r\n", "\n").replace("\r", "\n")
            for line in text.split("\n"):
                if line.strip():
                    print(f"[{stamp:6.1f}s] {line}", flush=True)
        if pending and time.time() >= next_send:
            cmd = pending.pop(0)
            print(f"[{time.time() - start:6.1f}s] >>> {cmd}", flush=True)
            ser.write((cmd + "\n").encode())
            next_send = time.time() + args.gap
    ser.close()


if __name__ == "__main__":
    main()
