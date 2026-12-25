"""Home-tile pictures in the look of the stock NBT Evo tile illustrations: shapes as polished metal tubes with dark
glass between them and a soft shadow under the picture (as the ConnectedDrive globe and the Media note are drawn).

Shapes are signed distance functions (negative inside), as in `nbte.lineicon`. A band of the shape's edge is lit
as a round tube (light from the upper left, a small highlight), the inside gets dark glass with a diagonal gloss.
Pure stdlib.

    picture_png("apps")                  PNG bytes of a 200 x 200 tile picture for an <imageIdModel> or a pad cell
    NAMES                                the pictures this module draws

Our own drawings, not BMW artwork.
"""
import math

from nbte import png
from nbte.lineicon import rounded_square

SIZE = 200                        # canvas of a tile picture
BAND = 5.5                        # half width of a tube, canvas units
METAL = (172, 163, 147)           # warm grey of the stock tile metal
GLASS = (26, 24, 22)              # the dark glass inside a shape
LIGHT = (-0.42, -0.62, 0.66)      # towards the light: upper left, in front


def _unit(x, y, z):
    length = math.sqrt(x * x + y * y + z * z) or 1.0
    return x / length, y / length, z / length


_LIGHT = _unit(*LIGHT)


def apps_shape(x, y):
    """Signed distance of four rounded squares in a 2 x 2 grid, and the centre of the nearest one."""
    best = None
    for cx in (62.0, 138.0):
        for cy in (52.0, 128.0):
            d = rounded_square(x, y, cx, cy, 32.0, 11.0)
            if best is None or d < best[0]:
                best = (d, cx, cy)
    return best


def browser_shape(x, y):
    """Signed distance of a globe: a ring with an equator and a meridian ellipse inside, and the globe's centre."""
    cx, cy, radius = 100.0, 92.0, 72.0
    ring = math.hypot(x - cx, y - cy) - radius
    equator = abs(y - cy) if abs(x - cx) <= radius else 1e9
    ex, ey = (x - cx) / 32.0, (y - cy) / radius
    meridian = abs(math.hypot(ex, ey) - 1.0) * 32.0
    # inside the ring the lines carve the glass: the tube follows them as it follows the ring
    return max(ring, -min(equator, meridian)), cx, cy


NAMES = {"apps": apps_shape, "browser": browser_shape}


def tube(shape, x, y, distance):
    """Colour of the tube surface over an edge band: diffuse light and a highlight on a round profile."""
    eps = 0.5
    gx = shape(x + eps, y)[0] - shape(x - eps, y)[0]
    gy = shape(x, y + eps)[0] - shape(x, y - eps)[0]
    glen = math.hypot(gx, gy) or 1.0
    t = max(-1.0, min(1.0, distance / BAND))
    nz = math.sqrt(max(0.0, 1.0 - t * t))
    nx, ny = gx / glen * t, gy / glen * t
    lx, ly, lz = _LIGHT
    diffuse = max(0.0, nx * lx + ny * ly + nz * lz)
    reflect_z = 2 * diffuse * nz - lz
    highlight = max(0.0, reflect_z) ** 24
    fade = 1.08 - 0.45 * y / SIZE                 # the lower part of the picture is darker, as on stock tiles
    return tuple(min(255.0, c * (0.28 + 0.9 * diffuse) * fade + 235 * 0.7 * highlight) for c in METAL)


def glass(x, y, cx, cy):
    """Dark glass inside a shape, with a faint gloss over its upper left half."""
    gloss = 0.10 if (x - cx) + (y - cy) < -8 else 0.03
    return tuple(c + (255 - c) * gloss for c in GLASS), 0.88


def shadow(x, y):
    """Opacity of the soft shadow under the picture."""
    k = ((x - 100) / 78) ** 2 + ((y - 182) / 12) ** 2
    return 0.6 * max(0.0, 1.0 - k) ** 1.5


def over(top, alpha, under, under_alpha):
    """`top` with opacity `alpha` composited over `under` (straight, not premultiplied, alpha)."""
    out_alpha = alpha + under_alpha * (1 - alpha)
    if out_alpha <= 0:
        return (0.0, 0.0, 0.0), 0.0
    mix = tuple((t * alpha + u * under_alpha * (1 - alpha)) / out_alpha for t, u in zip(top, under))
    return mix, out_alpha


def sample(shape, x, y):
    """Colour and opacity of one point of the picture."""
    distance, cx, cy = shape(x, y)
    colour, alpha = (0.0, 0.0, 0.0), shadow(x, y)
    if distance < 0:
        colour, alpha = over(*glass(x, y, cx, cy), colour, alpha)
    edge = abs(distance) - BAND
    if edge < 0.7:
        coverage = max(0.0, min(1.0, 0.5 - edge / 1.4))
        colour, alpha = over(tube(shape, x, y, distance), coverage, colour, alpha)
    return colour, alpha


def render(name, size=SIZE):
    """RGBA rows (floats) of the named picture, drawn for a 200 px canvas and scaled to `size`."""
    shape = NAMES[name]
    scale = SIZE / size
    offsets = ((0.25, 0.25), (0.75, 0.25), (0.25, 0.75), (0.75, 0.75))
    rows = []
    for py in range(size):
        row = []
        for px in range(size):
            points = [sample(shape, (px + dx) * scale, (py + dy) * scale) for dx, dy in offsets]
            alpha = sum(a for _, a in points) / len(points)
            colour = tuple(sum(c[i] * a for c, a in points) / (alpha * len(points)) if alpha else 0.0
                           for i in range(3))
            row.append(colour + (alpha,))
        rows.append(row)
    return rows


def picture_png(name, size=SIZE):
    """PNG bytes of the named picture on transparent background."""
    pixels = bytearray()
    for row in render(name, size):
        for r, g, b, a in row:
            pixels.extend((int(r + 0.5), int(g + 0.5), int(b + 0.5), int(a * 255 + 0.5)))
    return png.encode(size, size, bytes(pixels), mode="rgba")
