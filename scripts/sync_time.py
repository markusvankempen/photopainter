#!/usr/bin/env python3
"""Set the PhotoPainter clock from this Mac over USB serial.

  python3 scripts/sync_time.py                 # find the port, sync once
  python3 scripts/sync_time.py --every 60      # resync every 60 minutes
  python3 scripts/sync_time.py --port /dev/cu.usbmodem2101

Close `screen` first: only one program can hold the port.

Author: Markus van Kempen <Markus.van.Kempen@gmail.com>
"""
import argparse
import datetime
import glob
import sys
import time

import serial


def find_port():
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    return ports[0] if ports else None


def sync_confirmed(reply):
    return any(line.lstrip(" >").startswith("synced ")
               for line in reply.replace("\r", "").splitlines())


def sync_once(port):
    with serial.Serial(port, 115200, timeout=0.2) as ser:
        ser.reset_input_buffer()
        ser.write(b"\n")
        time.sleep(0.2)
        stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d %H:%M:%S")
        ser.write(f"syncutc {stamp}\n".encode())
        deadline = time.time() + 180  # startup and a daily greeting can require several redraws
        reply = ""
        while time.time() < deadline:
            reply += ser.read(256).decode(errors="replace")
            if sync_confirmed(reply):
                break
            if any(error in reply for error in (
                "use sync", "unknown command", "cannot ", "invalid or ambiguous",
                "RTC write verification failed", "too many waiting commands",
            )):
                break
        for line in reply.replace("\r", "").splitlines():
            if line.strip():
                print(line.strip())
        if not sync_confirmed(reply):
            print("no confirmation. Is the new firmware flashed?")
            return False
        return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port")
    ap.add_argument("--every", type=int, metavar="MIN", help="repeat every MIN minutes")
    a = ap.parse_args()

    while True:
        port = a.port or find_port()
        success = False
        if not port:
            print("no /dev/cu.usbmodem* found. Plug in the frame.")
        else:
            try:
                print(f"{port}: {datetime.datetime.now():%Y-%m-%d %H:%M:%S}")
                success = sync_once(port)
            except serial.SerialException as e:
                print(f"cannot use {port}: {e}")
        if not a.every:
            return 0 if success else 1
        time.sleep(a.every * 60)


if __name__ == "__main__":
    sys.exit(main())
