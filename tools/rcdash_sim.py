#!/usr/bin/env python3
"""rcdash_sim.py - pretend to be the ESP32: send RCD1 lines (as RaceChrono would drive them) to the head unit side.

Without a car, phone or ESP32 this drives the whole receiving chain: rcdash-qnx -> screen.txt -> RCDash screen.

  python3 rcdash_sim.py --udp 127.0.0.1:50010            UDP (emulator with a udp hostfwd, or a host build)
  python3 rcdash_sim.py --serial /dev/cu.usbserial-XXXX  an FTDI USB-UART cable into the head unit's USB
                                                        (sim on a laptop instead of the ESP32; 57600 baud)
  python3 rcdash_sim.py --stdout                         just print the lines

Options: --rate 10 (lines/s), --lap 80 (lap length in s), --laps 0 (0 = forever), --waiting 2 (s of "ble=0" first)
"""
import argparse
import math
import os
import socket
import sys
import time


def checksum(body):
    x = 0
    for ch in body.encode():
        x ^= ch
    return "%02X" % x


def make_line(ble, values, err=""):
    """values: dict key -> int or None. Same format as rcd_format() in src/rcd_line.c."""
    keys = ["lap", "lt", "best", "bl", "prev", "dlt", "sec", "spd"]
    body = "RCD1 ble=%d" % (1 if ble else 0)
    for k in keys:
        v = values.get(k)
        body += " %s=%s" % (k, "-" if v is None else int(v))
    if err:
        body += " err=" + err
    return body + "*" + checksum(body) + "\n"


class Track:
    """A made-up lap: speed varies along the lap, each lap is a bit faster or slower than the last."""

    def __init__(self, lap_s=80.0, sectors=3):
        self.lap_s = lap_s
        self.sectors = sectors
        self.lap = 1
        self.lap_start = 0.0
        self.best = None
        self.best_lap = None
        self.prev = None
        self.this_len = lap_s

    def state(self, t):
        if t - self.lap_start >= self.this_len:              # lap finished
            done = self.this_len
            self.prev = done
            if self.best is None or done < self.best:
                self.best, self.best_lap = done, self.lap
            self.lap += 1
            self.lap_start += done
            self.this_len = self.lap_s + 1.5 * math.sin(self.lap * 1.7)   # next lap: +-1.5 s
        lt = t - self.lap_start
        frac = lt / self.this_len
        sector_len = self.this_len / self.sectors
        sec = lt - int(lt / sector_len) * sector_len
        ref = self.best if self.best else self.lap_s
        delta = (self.this_len - ref) * frac if self.best else None
        speed_kmh = 120 + 60 * math.sin(frac * 2 * math.pi * 4)
        return {
            "lap": self.lap,
            "lt": lt * 1000,
            "best": self.best * 1000 if self.best else None,
            "bl": self.best_lap,
            "prev": self.prev * 1000 if self.prev else None,
            "dlt": delta * 1000 if delta is not None else None,
            "sec": sec * 1000,
            "spd": speed_kmh * 10,
        }


def open_sink(args):
    if args.udp:
        host, _, port = args.udp.rpartition(":")
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        addr = (host or "127.0.0.1", int(port))
        return lambda line: s.sendto(line.encode(), addr)
    if args.serial:
        import termios
        fd = os.open(args.serial, os.O_WRONLY | os.O_NOCTTY)
        if os.isatty(fd):
            attrs = termios.tcgetattr(fd)
            attrs[4] = attrs[5] = termios.B57600
            attrs[1] &= ~termios.OPOST
            termios.tcsetattr(fd, termios.TCSANOW, attrs)
        return lambda line: os.write(fd, line.encode())
    return lambda line: (sys.stdout.write(line), sys.stdout.flush())


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--udp", help="host:port")
    g.add_argument("--serial", help="tty path (FTDI USB-UART cable)")
    g.add_argument("--stdout", action="store_true")
    ap.add_argument("--rate", type=float, default=10.0)
    ap.add_argument("--lap", type=float, default=80.0, help="lap length, seconds")
    ap.add_argument("--laps", type=int, default=0, help="stop after this many laps (0 = forever)")
    ap.add_argument("--waiting", type=float, default=2.0, help="seconds of ESP32-alive-but-no-RaceChrono first")
    ap.add_argument("--speedup", type=float, default=1.0, help="run the clock faster (tests)")
    args = ap.parse_args()

    send = open_sink(args)
    track = Track(args.lap)
    t0 = time.time()
    period = 1.0 / args.rate
    while True:
        t = (time.time() - t0) * args.speedup
        if t < args.waiting:
            send(make_line(False, {}))
            time.sleep(1.0)
            continue
        st = track.state(t - args.waiting)
        if args.laps and st["lap"] > args.laps:
            break
        send(make_line(True, st))
        time.sleep(period)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
