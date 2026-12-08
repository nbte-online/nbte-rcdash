#!/usr/bin/env python3
"""screen_review - show the RCDash screen in the emulator for a set of receiver states, all on one picture.

Emulator only. Every case is an ESP32 line plus the link state; the screen text is made by the server's own
formatter (src/rcd_line.c, host build), written to /dev/shmem/rcdash/screen.txt in the guest, and the app is asked
to open its screen (nbte_dev.hpp). The server is on hold meanwhile, so it does not replace the text.

  screen_review.py                 the sheet in work/rcdash-screen.png
  screen_review.py --out FILE.png
  screen_review.py --check GOLDEN.png   compare with an earlier sheet; exit status 1 and the new one in work/
"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.dirname(HERE)
ROOT = os.path.dirname(os.path.dirname(APP))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "vendor"))
sys.path.insert(0, HERE)

import rcdash_sim                                                           # noqa: E402
from nbte.emu import screens                                         # noqa: E402

STATE = "/dev/shmem/rcdash"
LAP = {"lap": 5, "lt": 83456, "best": 81900, "bl": 3, "prev": 82300, "dlt": -420, "sec": 28100, "spd": 1423}
SLOW_LAP = dict(LAP, lap=12, lt=605432, best=598760, bl=11, prev=611230, dlt=12340, spd=2876)
# name, line (None = nothing received yet), seconds since the last line, lines per second, source
CASES = [
    {"name": "nothing yet", "line": None, "age": -1, "rate": 0, "source": None},
    {"name": "waiting for RaceChrono", "line": rcdash_sim.make_line(False, {}), "age": 0, "rate": 10,
     "source": "UDP 192.168.100.142"},
    {"name": "live, faster", "line": rcdash_sim.make_line(True, LAP), "age": 0, "rate": 10,
     "source": "UDP 192.168.100.142"},
    {"name": "live, slower, long times", "line": rcdash_sim.make_line(True, SLOW_LAP), "age": 0, "rate": 25,
     "source": "USB serusb1"},
    {"name": "link lost", "line": rcdash_sim.make_line(True, LAP), "age": 7, "rate": 0,
     "source": "UDP 192.168.100.142"},
    {"name": "rejected equation", "line": rcdash_sim.make_line(True, LAP, err="dlt:1"), "age": 0, "rate": 10,
     "source": "USB serusb1"},
]


def formatter(folder):
    """Host build of the server's line parser and screen formatter."""
    binary = os.path.join(folder, "rcd_line_host")
    subprocess.run(["cc", "-std=c11", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE", "-I", os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "vendor", "nbte", "c"),
                    "-I", os.path.join(APP, "src"), os.path.join(APP, "tests", "line_host.c"),
                    os.path.join(APP, "src", "rcd_line.c"), "-o", binary], check=True)
    return binary


def screen_text(binary, case):
    done = subprocess.run([binary, "screen", case["line"] or "-", str(case["age"]), str(case["rate"]),
                           case["source"] or "-"], capture_output=True, text=True, check=True)
    return done.stdout


def main(argv):
    with tempfile.TemporaryDirectory() as folder:
        binary = formatter(folder)
        texts = [(case["name"], screen_text(binary, case)) for case in CASES]
    screens.text_review_main(argv, STATE, texts, "rcdash-screen", os.path.join(ROOT, "work"))


if __name__ == "__main__":
    main(sys.argv[1:])
