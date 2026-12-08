"""RCDash tests on the host (no car, no phone, no ESP32, no QNX toolchain needed):

  * line format / screen text (src/rcd_line.c through tests/line_host.c)
  * the simulator speaks the same format as the C code
  * the ESP32's RaceChrono Monitor logic against a fake app (tests/proto_host.cpp)
  * the server end to end: UDP datagrams and a pty standing in for /dev/serusbN -> screen.txt

Run: python3 -m unittest discover -s RCDash/tests -v   (from apps/)
"""
import filecmp
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SDK = os.path.join(ROOT, "vendor", "nbte", "c")
SRC = os.path.join(ROOT, "src")
SKETCH = os.path.join(ROOT, "esp32", "rcdash_esp32")
sys.path.insert(0, os.path.join(ROOT, "tools"))
import rcdash_sim  # noqa: E402

CFLAGS = ["-std=c11", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE", "-Wall", "-Wextra", "-Werror", "-I", SDK, "-I", SRC]
BIN = {}


def setUpModule():
    d = tempfile.mkdtemp(prefix="rcdash-test-")
    BIN["dir"] = d
    for name, srcs in {"line": ["tests/line_host.c", "src/rcd_line.c"], "server": ["src/rcdash.c", "src/rcd_line.c"]}.items():
        out = os.path.join(d, name)
        subprocess.run(["cc", *CFLAGS, *[os.path.join(ROOT, s) for s in srcs], "-o", out], check=True)
        BIN[name] = out
    obj = os.path.join(d, "rcd_line.o")
    subprocess.run(["cc", *CFLAGS, "-c", os.path.join(SRC, "rcd_line.c"), "-o", obj], check=True)
    BIN["proto"] = os.path.join(d, "proto")
    subprocess.run(["c++", "-std=c++11", "-Wall", "-Wextra", "-Werror", "-I", SDK, "-I", SRC, "-I", SKETCH,
                    os.path.join(HERE, "proto_host.cpp"), obj, "-o", BIN["proto"]], check=True)


def tearDownModule():
    shutil.rmtree(BIN["dir"], ignore_errors=True)


def line_tool(*args):
    r = subprocess.run([BIN["line"], *map(str, args)], capture_output=True, text=True)
    return r.stdout


def screen(line, age=0, rate=10, source="USB serusb1"):
    return line_tool("screen", line or "-", age, rate, source or "-").splitlines()


FULL = {"lap": 5, "lt": 83456, "best": 81900, "bl": 3, "prev": 82300, "dlt": -420, "sec": 28100, "spd": 1423}


class LineFormat(unittest.TestCase):
    def test_parse_full(self):
        out = line_tool("parse", rcdash_sim.make_line(True, FULL))
        self.assertEqual(out.strip(), "ok ble=1 have=0xff lap=5 lt=83456 best=81900 bl=3 prev=82300 dlt=-420 sec=28100 spd=1423")

    def test_sim_matches_c_format(self):
        # the exact line proto_host.cpp prints (built by rcd_format via RcdMonitor::line)
        want = "RCD1 ble=1 lap=5 lt=83456 best=81900 bl=3 prev=82300 dlt=-420 sec=- spd=1423*36\n"
        vals = dict(FULL, sec=None)
        self.assertEqual(rcdash_sim.make_line(True, vals), want)

    def test_bad_checksum_and_garbage(self):
        good = rcdash_sim.make_line(True, FULL).strip()
        self.assertEqual(line_tool("parse", good[:-2] + "00").strip(), "bad")
        self.assertEqual(line_tool("parse", "hello").strip(), "bad")
        self.assertEqual(line_tool("parse", good.replace("lap=5", "lap=6")).strip(), "bad")

    def test_noise_before_line_and_missing_values(self):
        line = rcdash_sim.make_line(False, {})
        out = line_tool("parse", "\x7f#~RCD1 bl" + line).strip()       # half line in front after plugging in
        self.assertEqual(out, "ok ble=0 have=0x0")

    def test_unknown_key_and_err(self):
        body = "RCD1 ble=1 lap=2 newthing=7 err=dlt:1"
        out = line_tool("parse", body + "*" + rcdash_sim.checksum(body)).strip()
        self.assertEqual(out, "ok ble=1 have=0x1 lap=2 err=dlt:1")

    def test_time_format(self):
        self.assertEqual(line_tool("time", 83456, 2).strip(), "1:23.45")
        self.assertEqual(line_tool("time", 83456, 1).strip(), "1:23.4")
        self.assertEqual(line_tool("time", 5000, 2).strip(), "0:05.00")
        self.assertEqual(line_tool("time", -1, 2).strip(), "-")


class Screen(unittest.TestCase):
    def test_live(self):
        s = screen(rcdash_sim.make_line(True, FULL))
        self.assertEqual(s, ["Delta  -0.42   faster", "Lap 5   1:23.4", "Best 1:21.90  (lap 3)", "Last 1:22.30  +0.40",
                             "Sector 0:28.10   142 km/h", "USB serusb1  10 Hz  live"])

    def test_slower(self):
        self.assertEqual(screen(rcdash_sim.make_line(True, dict(FULL, dlt=1234)))[0], "Delta  +1.23   slower")

    def test_waiting_for_racechrono(self):
        s = screen(rcdash_sim.make_line(False, {}))
        self.assertEqual(s[0], "Delta  --")
        self.assertEqual(s[5], "ESP32 OK - waiting for RaceChrono")

    def test_stale_keeps_laps_hides_live(self):
        s = screen(rcdash_sim.make_line(True, FULL), age=7)
        self.assertEqual(s[0], "Delta  --")
        self.assertEqual(s[2], "Best 1:21.90  (lap 3)")        # finished laps stay useful
        self.assertEqual(s[4], "Sector --   -- km/h")
        self.assertEqual(s[5], "USB serusb1  lost 7 s")

    def test_nothing_yet(self):
        s = screen(None, age=-1, source=None)
        self.assertEqual(len(s), 6)
        self.assertEqual(s[5], "No data from ESP32 yet")

    def test_rows_fit_the_screen(self):
        """The HMI cuts a row after about 33 characters (RCD_SCREEN_COLUMNS, measured with tools/screen_review.py)."""
        slow = dict(FULL, lap=99, lt=3599990, best=3599990, bl=98, prev=3599990, dlt=-99990, sec=3599990, spd=3999)
        lines = [rcdash_sim.make_line(True, slow), rcdash_sim.make_line(True, dict(slow, dlt=99990)),
                 rcdash_sim.make_line(False, {})] + [rcdash_sim.make_line(True, FULL, err="best:%d" % kind)
                                                     for kind in (1, 2, 5, 8, 9)]
        for source in ("UDP 192.168.100.142", "USB serusb12"):
            for line in lines + [None]:
                for age in (0, 99, 5999, 99999):
                    for row in screen(line, age=age, rate=99, source=source):
                        self.assertLessEqual(len(row), 33, row)

    def test_rejected_equation(self):
        s = screen(rcdash_sim.make_line(True, FULL, err="dlt:1"))
        self.assertEqual(s[5], "Rejected dlt: no such variable")


class Esp32Protocol(unittest.TestCase):
    def test_proto_host(self):
        r = subprocess.run([BIN["proto"]], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("all checks passed", r.stdout)

    def test_sketch_copies_in_sync(self):
        for f in ("rcd_line.h", "rcd_line.c"):
            self.assertTrue(filecmp.cmp(os.path.join(SRC, f), os.path.join(SKETCH, f), shallow=False),
                            "%s in the sketch differs from src/ - run build.sh" % f)


def free_udp_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Server(unittest.TestCase):
    def start(self, conf):
        self.state = tempfile.mkdtemp(prefix="rcdash-state-")
        with open(os.path.join(self.state, "rcdash.conf"), "w") as f:
            f.write(conf)
        self.proc = subprocess.Popen([BIN["server"], "serve", "--state", self.state],
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(self.stop)

    def stop(self):
        subprocess.run([BIN["server"], "stop", "--state", self.state], capture_output=True)
        if self.proc.poll() is None:
            self.proc.kill()
        self.proc.wait()
        shutil.rmtree(self.state, ignore_errors=True)

    def screen_text(self):
        try:
            with open(os.path.join(self.state, "screen.txt")) as f:
                return f.read()
        except OSError:
            return ""

    def wait_screen(self, needle, timeout=5.0):
        end = time.time() + timeout
        while time.time() < end:
            t = self.screen_text()
            if needle in t:
                return t
            time.sleep(0.05)
        self.fail("screen never showed %r, last:\n%s" % (needle, self.screen_text()))

    def log(self):
        with open(os.path.join(self.state, "rcdash.log")) as f:
            return f.read()

    def test_udp(self):
        port = free_udp_port()
        self.start("serial=none\nudp_port=%d\n" % port)
        self.wait_screen("No data from ESP32")
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.addCleanup(s.close)
        s.sendto(rcdash_sim.make_line(False, {}).encode(), ("127.0.0.1", port))
        self.wait_screen("ESP32 OK - waiting for RaceChrono")
        s.sendto(b"RCD1 ble=1 lap=9*00\n", ("127.0.0.1", port))          # bad checksum: ignored
        s.sendto(rcdash_sim.make_line(True, FULL).encode(), ("127.0.0.1", port))
        t = self.wait_screen("Delta  -0.42   faster")
        self.assertIn("UDP 127.0.0.1", t)
        self.assertNotIn("Lap 9", t)
        self.assertIn("dropped line", self.log())
        r = subprocess.run([BIN["server"], "status", "--state", self.state], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        self.assertIn("Best 1:21.90", r.stdout)
        t = self.wait_screen("lost 3 s", timeout=6)                # stale after RCD_STALE_S
        self.assertIn("Delta  --", t)

    def test_serial_pty(self):
        import termios
        master, slave = os.openpty()
        self.addCleanup(os.close, master)
        attrs = termios.tcgetattr(slave)                                  # canonical like the car's tty, but no echo:
        attrs[3] &= ~termios.ECHO                                         # nobody drains the master side here
        termios.tcsetattr(slave, termios.TCSANOW, attrs)
        name = os.ttyname(slave)
        self.start("serial=%s\nudp_port=0\n" % name)
        time.sleep(1.5)                                                   # server opens the port on its 1 s scan
        sim = rcdash_sim.Track(lap_s=10.0)
        for i in range(30):                                               # 3 s of a 10 s lap at 10 lines/s, split writes
            line = rcdash_sim.make_line(True, sim.state(i * 0.1)).encode()
            os.write(master, line[:7])
            os.write(master, line[7:])
            time.sleep(0.02)
        t = self.wait_screen("Hz  live")
        self.assertIn("USB " + os.path.basename(name), t)
        self.assertIn("Lap 1", t)
        os.close(slave)
        self.assertIn("opened " + name, self.log())

    def test_single_instance(self):
        self.start("serial=none\nudp_port=0\n")
        self.wait_screen("No data")
        r = subprocess.run([BIN["server"], "serve", "--state", self.state], capture_output=True, text=True, timeout=5)
        self.assertIn("already running", r.stdout)


if __name__ == "__main__":
    unittest.main()
