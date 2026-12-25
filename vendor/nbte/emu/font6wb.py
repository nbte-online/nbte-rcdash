"""Self-test of the 6WB text font against nbte.nav.WB_GLYPHS, on the running emulator (the real 6WB firmware).

    python3 -m nbte.emu.font6wb check        ~30 s: the Ukrainian alphabet, Latin and Greek samples are drawn, the
                                             characters nav leaves out are not; then a street as PlayNav sends it
    python3 -m nbte.emu.font6wb scan [OUT]   ~40 min: every code point of the scanned blocks; prints the drawn ranges
                                             (WB_GLYPHS) and, with OUT, writes {"have": [...], "missing": [...]}

Each character goes alone into the cluster's street field (TextareaSetText, UTF-16BE) through kombi-sim's
/api/v1/hudterm; the field's pixels (QMP screendump of the 6WB console) are compared with those of '?' (what the
firmware draws for a missing glyph) and of a blank. Exit 1 when the firmware and WB_GLYPHS disagree.
"""
import json
import os
import struct
import sys
import tempfile
import time
import urllib.request

from nbte import nav
from nbte.emu import qmp, runs

STREET_BOX = (400, 88, 880, 132)        # cluster pixels of the street field (1280 x 480)
# Blocks with any glyph (a probe of 4 code points in every 256 of the BMP, 2026-12-21), scanned whole
SCAN = ((0x20, 0x7F), (0xA0, 0x250), (0x2B0, 0x300), (0x370, 0x700), (0x900, 0xA00), (0xE00, 0xF00),
        (0x2000, 0x2400), (0x25A0, 0x2600), (0xFB00, 0xFF00))
UKRAINIAN = "АБВГҐДЕЄЖЗИІЇЙКЛМНОПРСТУФХЦЧШЩЬЮЯабвгґдеєжзиіїйклмнопрстуфхцчшщьюя’"
SAMPLES = UKRAINIAN + "ЁЫЭъыэ" + "ÄÖÜßéŁłČčŞşĞğ" + "ΑΩαω" + "–—«»„“€№"
LEFT_OUT = "\u02bc\u00ad\u2190\u20b4"   # nav substitutes or drops these: the firmware must lack them


class Cluster:
    """The running 6WB: put a text into the street field, read the field's pixels."""

    def __init__(self):
        url = runs.kombi_url()
        if not url:
            raise SystemExit("no kombi-sim URL: start the emulator (python3 tools/emu.py)")
        self.url = url + "/api/v1/hudterm"
        self.qmp = runs.require(runs.sixwb_run(), "6WB") / "qmp.sock"
        self.frame = os.path.join(tempfile.mkdtemp(prefix="font6wb-"), "cluster.ppm")

    def send(self, messages):
        """Send [(instance, function, data)] through kombi-sim to the 6WB."""
        body = json.dumps({"messages": [{"inst": inst, "fkt": fkt, "data_hex": data.hex()}
                                        for inst, fkt, data in messages]}).encode()
        request = urllib.request.Request(self.url, body, {"Content-Type": "application/json"})
        with urllib.request.urlopen(request, timeout=10) as reply:
            if not json.load(reply).get("ok"):
                raise RuntimeError("kombi-sim refused the messages")

    def street(self):
        """The raw RGB pixels of the street field in the current cluster frame."""
        qmp.command(self.qmp, "screendump", filename=self.frame, format="ppm", device="cluster")
        with open(self.frame, "rb") as f:
            raw = f.read()
        magic, size, _depth, pixels = raw.split(b"\n", 3)
        width = int(size.split()[0])
        x0, y0, x1, y1 = STREET_BOX
        return b"".join(pixels[(y * width + x0) * 3:(y * width + x1) * 3] for y in range(y0, y1))

    def shows(self, text):
        """The street field's pixels once they stop changing after text was sent raw (UTF-16BE)."""
        self.send([(0, 0x210, struct.pack(">HB", 0x1A, 0) + text.encode("utf-16-be") + b"\0\0"),
                   (0, 0x204, struct.pack(">HB", 0x1A, 1))])
        time.sleep(0.25)
        seen = self.street()
        for _ in range(6):
            time.sleep(0.15)
            again = self.street()
            if again == seen:
                return seen
            seen = again
        return seen


def drawn(cluster, characters):
    """{character: True if the firmware draws a glyph for it}."""
    missing = {cluster.shows("?"), cluster.shows(" ")}
    return {c: c == "?" or cluster.shows(c) not in missing for c in characters}


def ranges(codes):
    """Code points as sorted (first, last) runs."""
    out = []
    for code in sorted(codes):
        if out and code == out[-1][1] + 1:
            out[-1][1] = code
        else:
            out.append([code, code])
    return [tuple(r) for r in out]


def check():
    """Quick font check; 0 when the firmware and nbte.nav agree."""
    cluster = Cluster()
    t0 = time.time()
    result = drawn(cluster, SAMPLES + LEFT_OUT)
    wrong = [c for c in SAMPLES if not result[c]] + [c for c in LEFT_OUT if result[c]]
    table = [c for c in SAMPLES + LEFT_OUT if result[c] != nav.wb_glyph(c)]
    street = "вул. Мар\u02bcяни Ґудзик"
    cluster.send([m for m in nav.show_messages("right", "150", "м", "cluster", street)])
    time.sleep(0.5)
    shown = cluster.street()
    alone = cluster.shows(nav.font_text(street))
    print("%d characters in %d s" % (len(result), time.time() - t0))
    for c in wrong:
        print("U+%04X %s: firmware %s" % (ord(c), c, "draws it" if result[c] else "has no glyph"))
    for c in table:
        print("U+%04X %s: nbte.nav.WB_GLYPHS says %s" % (ord(c), c, nav.wb_glyph(c)))
    if shown != alone:
        print("the street PlayNav sends is not drawn as font_text gives it")
    ok = not wrong and not table and shown == alone
    print("font check: " + ("ok" if ok else "FAILED"))
    return 0 if ok else 1


def scan(out=None):
    """Full scan of the SCAN blocks; 0 when the drawn set equals nbte.nav.WB_GLYPHS there."""
    cluster = Cluster()
    codes = [code for first, end in SCAN for code in range(first, end)]
    t0 = time.time()
    result = drawn(cluster, [chr(code) for code in codes])
    have = [ord(c) for c, yes in result.items() if yes] + [0x20, 0xA0]    # the spaces draw blank
    have = sorted(set(have))
    print("%d of %d drawn in %d s" % (len(have), len(codes), time.time() - t0))
    print("WB_GLYPHS = " + ", ".join("(0x%X, 0x%X)" % r for r in ranges(have)))
    table = {code for first, last in nav.WB_GLYPHS for code in range(first, last + 1)}
    differ = sorted(set(have) ^ (table & set(codes) | (set(have) - set(codes))))
    if out:
        with open(out, "w") as f:
            json.dump({"have": have, "missing": [c for c in codes if c not in have]}, f)
    print("same as nbte.nav.WB_GLYPHS" if not differ else
          "differs from nbte.nav.WB_GLYPHS at " + " ".join("U+%04X" % c for c in differ))
    return 0 if not differ else 1


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    if args[:1] == ["check"]:
        return check()
    if args[:1] == ["scan"]:
        return scan(args[1] if len(args) > 1 else None)
    raise SystemExit(__doc__)


if __name__ == "__main__":
    sys.exit(main())
