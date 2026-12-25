"""Minimal PNG writer and reader (stdlib only) for frames grabbed from the emulator."""
import struct
import zlib

_CHANNELS = {"rgb": (3, 2), "rgba": (4, 6), "gray": (1, 0), "graya": (2, 4)}  # mode: channels, PNG colour type


def _chunk(kind, body):
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))


def encode(width, height, pixels, mode="rgb"):
    """PNG bytes for 8-bit pixels of a mode (rgb, rgba, gray, graya), rows top to bottom."""
    channels, colour_type = _CHANNELS[mode]
    stride = width * channels
    if len(pixels) < stride * height:
        raise ValueError(f"{len(pixels)} bytes is too short for {width}x{height} {mode}")
    raw = b"".join(b"\0" + pixels[y * stride:(y + 1) * stride] for y in range(height))
    header = struct.pack(">IIBBBBB", width, height, 8, colour_type, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + _chunk(b"IHDR", header) + _chunk(b"IDAT", zlib.compress(raw)) + _chunk(b"IEND", b"")


def crop(width, pixels, box, mode="rgb"):
    """(cropped width, cropped height, pixels) for box = (left, top, right, bottom)."""
    channels = _CHANNELS[mode][0]
    left, top, right, bottom = box
    rows = [pixels[(y * width + left) * channels:(y * width + right) * channels] for y in range(top, bottom)]
    return right - left, bottom - top, b"".join(rows)


def decode(data):
    """(width, height, mode, pixels) of an 8-bit, non-interlaced, non-palette PNG; ValueError for others."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    width, height, depth, colour_type, _, _, interlace = struct.unpack_from(">IIBBBBB", data, 16)
    mode = {colour: name for name, (_, colour) in _CHANNELS.items()}.get(colour_type)
    if depth != 8 or interlace or mode is None:
        raise ValueError(f"unsupported PNG: depth {depth}, colour type {colour_type}, interlace {interlace}")
    packed, pos = b"", 8
    while pos < len(data):
        size, kind = struct.unpack_from(">I4s", data, pos)
        if kind == b"IDAT":
            packed += data[pos + 8:pos + 8 + size]
        pos += size + 12
    raw = zlib.decompress(packed)
    channels = _CHANNELS[mode][0]
    stride = width * channels
    rows, previous = [], bytes(stride)
    for y in range(height):
        start = y * (stride + 1)
        row = _unfilter(raw[start], raw[start + 1:start + 1 + stride], previous, channels)
        rows.append(row)
        previous = row
    return width, height, mode, b"".join(rows)


def _unfilter(kind, line, above, step):
    if kind == 0:
        return bytes(line)
    out = bytearray(line)
    if kind == 2:
        return bytes((value + up) & 0xff for value, up in zip(line, above))
    for i in range(len(out)):
        left = out[i - step] if i >= step else 0
        up = above[i]
        if kind == 1:
            predicted = left
        elif kind == 3:
            predicted = (left + up) >> 1
        elif kind == 4:
            corner = above[i - step] if i >= step else 0
            estimate = left + up - corner
            near = (abs(estimate - left), abs(estimate - up), abs(estimate - corner))
            predicted = (left, up, corner)[near.index(min(near))]
        else:
            raise ValueError(f"bad PNG filter {kind}")
        out[i] = (out[i] + predicted) & 0xff
    return bytes(out)
