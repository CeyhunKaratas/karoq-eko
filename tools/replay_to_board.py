"""Plays logger recordings to the gauge over USB, as if they came from the car.

Usage: python tools/replay_to_board.py COM4 [--speed 4] [--reset] data/log_0009.csv data/log_0013.csv ...
Each file starts with a simulated power-up (#BOOT). --reset clears the stored trip state first.
"""
import argparse
import sys
import time

import serial


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port")
    ap.add_argument("files", nargs="+")
    ap.add_argument("--speed", type=float, default=1.0, help="playback speed (1 = real time)")
    ap.add_argument("--reset", action="store_true")
    ap.add_argument("--fast-start", type=float, default=0,
                    help="play at this speed until the car first moves (skips the idle start)")
    ap.add_argument("--quiet-boot", action="store_true", help="no #BOOT: continue silently (state preparation)")
    a = ap.parse_args()

    s = serial.Serial()
    s.port, s.baudrate, s.timeout = a.port, 115200, 0
    s.dtr = s.rts = False   # do not reset the board
    s.open()

    def drain():
        data = s.read(4096)
        if data:
            for line in data.decode(errors="replace").splitlines():
                if line.startswith("#"):
                    print("   board:", line)

    if a.reset:
        s.write(b"#RESET\n")
        time.sleep(0.5)
    for path in a.files:
        print(f"== {path}")
        if not a.quiet_boot:
            s.write(b"#BOOT\n")
            time.sleep(0.2)
        t_prev, wall_prev = None, time.time()
        moving = not a.fast_start
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                if not line[:1].isdigit():
                    continue
                parts = line.split(",")
                t = int(parts[0]) / 1000.0
                if not moving and len(parts) > 3 and parts[1] == "010D" and parts[3].startswith("410D") \
                        and parts[3][4:6] not in ("", "00"):
                    moving = True
                    print("   car moves at", f"{t:.0f} s", "-> normal speed")
                speed = a.speed if moving else a.fast_start
                if t_prev is not None:
                    wait = (t - t_prev) / speed - (time.time() - wall_prev)
                    if wait > 0:
                        time.sleep(min(wait, 5 / speed))
                t_prev, wall_prev = t, time.time()
                s.write(line.rstrip("\r\n").encode() + b"\n")
                drain()
        time.sleep(1)
        drain()
    s.close()


if __name__ == "__main__":
    sys.exit(main())
