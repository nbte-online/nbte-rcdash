"""Menu-row icons in the look of the stock iDrive ID6 list icons: a white outline, about 2.5 px wide, on a
transparent background, no colour and no fill (measured on the stock "Personalise menu" gear: 39 x 39 px glyph).

Shapes are signed distance functions (negative inside); an outline is drawn where |distance| is under half the stroke
width, anti-aliased. Pure stdlib.

    icon_png("globe")              PNG bytes of a 48 x 48 icon for an <imageIdModel> of a menu row
    NAMES                          the icons this module draws

Our own drawings, not BMW artwork.
"""
import math

from nbte import png

SIZE = 48                    # canvas of a list-row icon
STROKE = 2.5                 # outline width in px
COLOUR = (255, 255, 255)
FEATHER = 0.7                # anti-aliasing half width in px


def circle(x, y, cx, cy, r):
    return math.hypot(x - cx, y - cy) - r


def ellipse(x, y, cx, cy, rx, ry):
    """Approximate signed distance to an ellipse: good enough for outlines a few px wide."""
    k = math.hypot((x - cx) / rx, (y - cy) / ry)
    return (k - 1) * min(rx, ry)


def segment(x, y, ax, ay, bx, by):
    """Distance to the line segment a-b."""
    px, py, vx, vy = x - ax, y - ay, bx - ax, by - ay
    t = max(0.0, min(1.0, (px * vx + py * vy) / (vx * vx + vy * vy)))
    return math.hypot(px - vx * t, py - vy * t)


_feather = [FEATHER]          # anti-aliasing half width in canvas units for the render in progress


def outline(distance):
    """Ink coverage 0..1 of a stroke centred on distance 0: the edge of a shape or a centre line."""
    edge = abs(distance) - STROKE / 2
    return max(0.0, min(1.0, 0.5 - edge / (2 * _feather[0])))


def globe(x, y):
    """A globe: rim, one meridian ellipse, the equator and two parallels, all inside the rim."""
    c, r = 24.0, 19.0
    rim = circle(x, y, c, c, r)
    strokes = [rim]
    if rim < 0:
        strokes += [ellipse(x, y, c, c, r * 0.45, r), segment(x, y, c - r, c, c + r, c)]
        for offset in (-r * 0.55, r * 0.55):
            half = math.sqrt(r * r - offset * offset)
            strokes.append(segment(x, y, c - half, c + offset, c + half, c + offset))
    return max(outline(d) for d in strokes)


def cloud_shape(x, y):
    """Signed distance of the cloud body: three lobes on a rounded base."""
    lobes = (circle(x, y, 20.5, 31.0, 7.0), circle(x, y, 28.5, 25.5, 9.0), circle(x, y, 36.5, 31.5, 6.5))
    base = max(abs(y - 33.5) - 4.0, abs(x - 28.5) - 8.5)
    return min(min(lobes), base)


def weather(x, y):
    """Sun behind a cloud: the sun's disc and rays stop a little before the cloud's outline."""
    body = cloud_shape(x, y)
    ink = outline(body)
    if body > STROKE * 1.2:
        sun = outline(circle(x, y, 17.0, 18.0, 6.5))
        for step in range(8):
            angle = step * math.pi / 4
            ca, sa = math.cos(angle), math.sin(angle)
            ray = segment(x, y, 17 + 10 * ca, 18 + 10 * sa, 17 + 13 * ca, 18 + 13 * sa)
            sun = max(sun, outline(ray))
        ink = max(ink, sun)
    return ink


def rounded_square(x, y, cx, cy, half, radius):
    """Signed distance of a square with rounded corners, centre (cx, cy), half side `half`."""
    qx, qy = abs(x - cx) - (half - radius), abs(y - cy) - (half - radius)
    return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - radius


def apps(x, y):
    """Four rounded squares in a 2 x 2 grid: the usual sign for a set of apps."""
    return max(outline(rounded_square(x, y, cx, cy, 7.5, 2.5)) for cx in (15.0, 33.0) for cy in (15.0, 33.0))


def installer(x, y):
    """An arrow down into an open tray: the usual sign for getting and installing something."""
    arrow = min(segment(x, y, 24.0, 7.0, 24.0, 29.0),          # shaft
                segment(x, y, 15.0, 20.5, 24.0, 29.5),         # head, left
                segment(x, y, 33.0, 20.5, 24.0, 29.5))         # head, right
    tray = min(segment(x, y, 8.0, 27.0, 8.0, 39.0),            # tray: two sides and the floor
               segment(x, y, 40.0, 27.0, 40.0, 39.0),
               segment(x, y, 8.0, 39.0, 40.0, 39.0))
    return max(outline(arrow), outline(tray))


def palette(x, y):
    """A painter's palette: a round board with a bite at the lower right and four dabs of paint."""
    board = max(circle(x, y, 24.0, 24.0, 18.5), -circle(x, y, 36.0, 36.0, 9.0))
    dabs = [circle(x, y, cx, cy, 1.4) for cx, cy in ((13.5, 26.0), (17.5, 16.5), (27.0, 13.5), (35.0, 20.0))]
    return max(outline(d) for d in dabs + [board])


NAMES = {"apps": apps, "globe": globe, "installer": installer, "palette": palette, "weather": weather}


def render(name, size=SIZE):
    """Coverage rows (floats 0..1) of the named icon, drawn for a 48 px canvas and scaled to `size`."""
    shape = NAMES[name]
    scale = SIZE / size
    _feather[0] = FEATHER * min(1.0, scale)   # a large icon keeps a sharp edge: the blur stays under a pixel
    samples = ((0.25, 0.25), (0.75, 0.25), (0.25, 0.75), (0.75, 0.75))
    return [[sum(shape((x + dx) * scale, (y + dy) * scale) for dx, dy in samples) / len(samples)
             for x in range(size)] for y in range(size)]


def icon_png(name, size=SIZE, colour=COLOUR):
    """PNG bytes of the named icon in `colour` on transparent background."""
    r, g, b = colour
    pixels = bytearray()
    for row in render(name, size):
        for ink in row:
            pixels.extend((r, g, b, int(ink * 255 + 0.5)))
    return png.encode(size, size, bytes(pixels), mode="rgba")
