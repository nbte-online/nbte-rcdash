"""Sheet of an app's own drawn screens in every state, made on this computer with the app's C drawing code.

    nbte gallery apps/<app>/gallery.json --out SHEET.png        draw every state, one under the other
    nbte gallery apps/<app>/gallery.json --check GOLDEN.png     compare with a kept sheet; exit 1 on a difference
    nbte gallery apps/<app>/gallery.json --list                 names of the states, in the order of the sheet

For screens an app paints itself with nbte_draw (EngineMon's dashboard). Screens made of the HMI's own labels and
buttons are looked at in the emulator (nbte.emu.screens) or as an outline (nbte statepreview). No emulator and no
firmware is needed, so text comes in the SDK's bitmap font. gallery.json, paths from its own folder:

    {"sources": ["tests/gallery_host.c", "src/em_dash.c"],      C files of the drawing program
     "include": ["src", "vendor/nbte/c"],
     "states": [{"name": "no data", "args": ["1440", "476"], "input": ["line", "line"]}]}

The program is called as `program ARGS... OUT.png` with the input lines on stdin and writes one PNG. Smaller pictures
are filled up with black to the largest one.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

from nbte import png
from nbte.emu import screens, tiles

CFLAGS = ["-std=c11", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE", "-Wall", "-Wextra", "-Werror"]


def build(config, folder, binary):
    """Compiles the app's drawing program for this computer."""
    include = [part for path in config.get("include", []) for part in ("-I", os.path.join(folder, path))]
    sources = [os.path.join(folder, path) for path in config["sources"]]
    subprocess.run(["cc", *CFLAGS, *include, *sources, "-o", binary, "-lm"], check=True)


def draw(binary, state, out):
    """(width, height, rgb pixels) of one state."""
    text = "".join(line + "\n" for line in state.get("input", []))
    done = subprocess.run([binary, *state.get("args", []), out], input=text, capture_output=True, text=True, timeout=60)
    if done.returncode:
        raise RuntimeError("state \"%s\": the drawing program failed (%d) %s"
                           % (state["name"], done.returncode, done.stderr.strip()))
    with open(out, "rb") as source:
        width, height, mode, pixels = png.decode(source.read())
    if mode == "rgba":
        rgb = bytearray(width * height * 3)
        for channel in range(3):
            rgb[channel::3] = pixels[channel::4]
        pixels = bytes(rgb)
    return width, height, pixels


def same_size(pictures):
    """The pictures filled up with black on the right and below to the largest width and height."""
    width, height = max(one[0] for one in pictures), max(one[1] for one in pictures)
    filled = []
    for own_width, own_height, pixels in pictures:
        stride, gap = own_width * 3, bytes((width - own_width) * 3)
        rows = [pixels[y * stride:(y + 1) * stride] + gap for y in range(own_height)]
        filled.append((width, height, b"".join(rows) + bytes(width * 3 * (height - own_height))))
    return filled


def pictures_of(path):
    """Every state of a gallery.json as equally large pictures, in its order."""
    with open(path, encoding="utf-8") as source:
        config = json.load(source)
    with tempfile.TemporaryDirectory(prefix="nbte-gallery-") as scratch:
        binary = os.path.join(scratch, "draw")
        build(config, os.path.dirname(os.path.abspath(path)), binary)
        return same_size([draw(binary, state, os.path.join(scratch, "state.png")) for state in config["states"]])


def main(argv=None):
    """Entry point of `nbte gallery`."""
    parser = argparse.ArgumentParser(prog="nbte gallery", description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("config", help="the app's gallery.json")
    parser.add_argument("--out", default="gallery.png", help="where the sheet goes (with --check: the rejected one)")
    parser.add_argument("--check", metavar="GOLDEN", help="compare with this sheet instead of saving")
    parser.add_argument("--list", action="store_true", help="only print the names of the states")
    args = parser.parse_args(argv)
    if args.list:
        with open(args.config, encoding="utf-8") as source:
            for number, state in enumerate(json.load(source)["states"], 1):
                print("%2d  %s" % (number, state["name"]))
        return 0
    if not shutil.which("cc"):
        print("nbte gallery: no C compiler (cc) on this computer", file=sys.stderr)
        return 2
    pictures = pictures_of(args.config)
    if args.check:
        tiles.check(screens.column(pictures), args.check, args.out, page_height=pictures[0][1])
    else:
        tiles.save(args.out, screens.column(pictures))
    return 0


if __name__ == "__main__":
    sys.exit(main())
