"""Lights of a theme that blink: the second frame of some pictures, as the parts that differ from the first one.

theme.json names the second frames by role, next to the pictures of the first frame:

    "pictures": {"background.sky": "sky.png"},
    "blink": {"background.sky": "sky-b.png"}

`nbte theme flat` writes <id>--<variant>.blink from both frames. The Themes app on the head unit writes these parts into
the textures the HMI has loaded already, so nothing is decoded there and the first frame can be put back.

The file, all numbers little endian:

    "NBLK", u32 version, u32 pictures
    picture: u32 width, height, channels (3 or 4), runs
    run:     u16 x, y, width, height, then the pixels of frame one and of frame two

Pictures are found in the HMI by their size, so a role can blink only when no other role has its size. Rows go from the
bottom up, as the HMI's textures do.
"""
import struct

from nbte import png

MAGIC = b"NBLK"
VERSION = 1
TILE = 16                       # pixels; a run is a row of neighbour tiles that differ
DIFFERENCE = 3                  # of 255: up to this it is noise; a higher limit cuts the edge of a glow into squares
MAX_BYTES = 4 * 1024 * 1024     # the Themes app reads no larger file
CHANNELS = {"rgb": 3, "rgba": 4}


class BlinkError(ValueError):
    """The two frames of a picture do not fit together."""


def _upside_down(pixels, stride):
    """The rows of a picture in reverse order."""
    return b"".join(bytes(pixels[at:at + stride]) for at in range(len(pixels) - stride, -1, -stride))


def _cut(pixels, stride, left, top, size, height):
    """HEIGHT rows of SIZE bytes from the byte column LEFT."""
    return b"".join(pixels[y * stride + left:y * stride + left + size] for y in range(top, top + height))


def _differs(first, second):
    """True when some value of the two pieces is further apart than noise."""
    return first != second and any(abs(a - b) > DIFFERENCE for a, b in zip(first, second))


def runs(first, second, width, height, channels):
    """The (x, y, width, height, pixels one, pixels two) of every row of tiles that differ."""
    stride, found = width * channels, []
    for y in range(0, height, TILE):
        rows, start = min(TILE, height - y), None
        for x in range(0, width + TILE, TILE):
            size = min(TILE, width - x) * channels
            lit = size > 0 and _differs(_cut(first, stride, x * channels, y, size, rows),
                                        _cut(second, stride, x * channels, y, size, rows))
            if lit and start is None:
                start = x
            elif not lit and start is not None:
                end, left = min(x, width), start * channels
                length = (end - start) * channels
                found.append((start, y, end - start, rows, _cut(first, stride, left, y, length, rows),
                              _cut(second, stride, left, y, length, rows)))
                start = None
    return found


def picture(first, second):
    """One picture of the file from the PNG data of its two frames, as the head unit stores them."""
    width, height, mode, one = png.decode(first)
    if (width, height, mode) != png.decode(second)[:3]:
        raise BlinkError("the two frames differ in size or in transparency")
    if mode not in CHANNELS:
        raise BlinkError("a blinking picture must be RGB or RGBA")
    channels = CHANNELS[mode]
    stride = width * channels
    found = runs(_upside_down(one, stride), _upside_down(png.decode(second)[3], stride), width, height, channels)
    if not found:
        raise BlinkError("the two frames look the same")
    parts = [struct.pack("<4I", width, height, channels, len(found))]
    parts += [struct.pack("<4H", *run[:4]) + run[4] + run[5] for run in found]
    return b"".join(parts)


def pack(frames):
    """The file for a list of (first, second) PNG data."""
    data = MAGIC + struct.pack("<2I", VERSION, len(frames)) + b"".join(picture(*pair) for pair in frames)
    if len(data) > MAX_BYTES:
        raise BlinkError("the frames differ in %d KB, the limit is %d KB" % (len(data) // 1024, MAX_BYTES // 1024))
    return data
