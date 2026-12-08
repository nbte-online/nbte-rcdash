"""Grab what the emulated displays show, as PNG (frames from idrive-web).

    python3 -m nbte.emu.frames cluster|hud|hmi [OUT.png]     whole display
    python3 -m nbte.emu.frames nav [OUT.png]                 nav area of the cluster (centre crop)
"""
import sys
import urllib.request

from nbte import png
from nbte.emu import runs

NAV_BOX = (480, 100, 800, 360)          # cluster pixels around the nav area (1280 x 480 frame)
SOURCES = {"cluster": ("/api/6wb/cluster", "rgb"), "hud": ("/api/6wb/hud", "rgb"), "hmi": ("/api/hmi/frame", "rgba")}


def grab(display, base_url=None):
    """(width, height, pixels, mode) of the newest frame; RuntimeError when the display has no frame yet."""
    path, mode = SOURCES[display]
    with urllib.request.urlopen((base_url or runs.WEB_URL) + path, timeout=10) as response:
        if response.status != 200:
            raise RuntimeError(f"{display}: no frame yet (HTTP {response.status})")
        return int(response.headers["X-Frame-W"]), int(response.headers["X-Frame-H"]), response.read(), mode


def save(display, out=None, box=None):
    """Writes the current frame of a display (optionally a box of it) as PNG; returns (path, width, height)."""
    width, height, pixels, mode = grab(display)
    if box:
        width, height, pixels = png.crop(width, pixels, box, mode)
    out = out or f"{display}.png"
    with open(out, "wb") as f:
        f.write(png.encode(width, height, pixels, mode))
    return out, width, height


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    display = args[0] if args else ""
    out = args[1] if len(args) > 1 else None
    if display == "nav":
        print(*save("cluster", out or "nav.png", NAV_BOX))
    elif display in SOURCES:
        print(*save(display, out))
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
