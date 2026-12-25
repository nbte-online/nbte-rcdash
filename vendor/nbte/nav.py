"""Nav hints on the cluster and head-up display: maneuver arrow + distance, drawn by the display firmware itself.

    python3 -m nbte.nav dump right 150 m [TARGET]        print the HUDTerminal messages
    python3 -m nbte.nav hudsend right 150 m [TARGET]     print the head unit command line (sdk/native/hudsend)
    python3 -m nbte.nav hudsend-hide [TARGET]
    python3 -m nbte.nav c-header                         the profiles and arrows as C tables
                                                         (apps/playnav/src/pn_arrows.h)

TARGET picks the display(s): cluster, hud, both (6WB, default both) or 6wa. Arrows: see ARROWS.

Profiles (handles, plane geometry, text encoding) differ per cluster generation:
  6WB      instance 0, nav area 0x17, distance/unit 0x1B/0x1C, plane 0x20 (0x1F is its hidden twin), 221 x 158 px,
           text encoding 00 = UTF-16BE with 00 00, only what the 6WB font draws (WB_GLYPHS; see font_text).
  6WB HUD  instance 2, same handles, plane 120 x 72 px. Shown only with HUD navigation coded and selected.
  6WA      instance 0, frame 1, distance/unit 3/4, picture 5 (6 is its hidden twin), glyph box (20,-10)-(120,90)
           with a 4 px margin (car-tested 2026-12-10: the box (70,20)-(170,120) sat low right on the HUD; 50 px left
           and 30 px up is right), text encoding 00 = UTF-16BE with a 00 00 terminator; a comma blanks the text.
           The 6WA mirrors its nav area (picture and texts) onto the HUD.

Pure message building, no I/O: transports live with their users (the emulator's kombi_nav,
sdk/native/hudsend on the car).
"""
import math
import struct
import sys
from dataclasses import dataclass
from typing import Callable

from nbte import hudterm

# Arrow polygons in the 6WB perspective plane (about 221 x 158 px), s16 pixels; other profiles scale them.
STRAIGHT = [(110, 20), (150, 70), (125, 70), (125, 140), (95, 140), (95, 70), (70, 70)]
RIGHT = [(95, 140), (95, 55), (135, 55), (135, 35), (170, 70), (135, 105), (135, 85), (125, 85), (125, 140)]
UTURN = [(120, 140), (120, 60), (100, 60), (100, 95), (115, 95), (87, 130), (60, 95), (75, 95), (75, 35),
         (145, 35), (145, 140)]


def _rotate(points, degrees, cx=110, cy=140):
    """Clockwise on screen (y down) around the arrow base."""
    a = math.radians(degrees)
    c, s = math.cos(a), math.sin(a)
    return [(round(cx + (x - cx) * c - (y - cy) * s), round(cy + (x - cx) * s + (y - cy) * c)) for x, y in points]


def _mirror(points):
    return [(220 - x, y) for x, y in points]


SLIGHT_RIGHT = _rotate(STRAIGHT, 40)
ARROWS = {
    "straight": STRAIGHT,
    "slight_right": SLIGHT_RIGHT,
    "right": RIGHT,
    "slight_left": _mirror(SLIGHT_RIGHT),
    "left": _mirror(RIGHT),
    "uturn": UTURN,
}

DEMO_ROUTE = [("straight", "800", "m"), ("straight", "500", "m"), ("straight", "300", "m"), ("right", "150", "m"),
              ("right", "50", "m"), ("straight", "1.2", "km"), ("slight_left", "600", "m"), ("left", "200", "m"),
              ("left", "80", "m"), ("straight", "300", "m"), ("uturn", "100", "m"), ("straight", "50", "m")]

WHITE = 4          # FillColor palette index
TEXT_LIMIT = 32    # TextareaSetText characters
FILLED = 3         # ImageAddPolygon style


# What the 6WB text font draws (BO03 firmware in the emulator, 2026-12-21: every code point sent alone as UTF-16 to
# the street field, the frame compared with '?' and blank). Ranges (first, last); the same font serves distance
# and unit (its comma is blank there). In: Latin, Greek, Cyrillic with Ґ, Hebrew, Arabic, Devanagari, Thai, math
# signs, super- and subscript digits. Not in: U+02BC, ₴, arrows, CJK, emoji.
WB_GLYPHS = ((0x20, 0x7E), (0xA0, 0xAC), (0xAE, 0x17F), (0x18F, 0x18F), (0x192, 0x192), (0x1A0, 0x1A1), (0x1AF, 0x1B0),
             (0x218, 0x21B), (0x237, 0x237), (0x2BB, 0x2BB), (0x2C6, 0x2C7), (0x2C9, 0x2C9), (0x2D8, 0x2DD),
             (0x37E, 0x37E), (0x384, 0x38A), (0x38C, 0x38C), (0x38E, 0x3A1), (0x3A3, 0x3CE), (0x3D1, 0x3D1),
             (0x3D5, 0x3D5), (0x400, 0x45F), (0x490, 0x493), (0x496, 0x497), (0x49A, 0x49D), (0x4A2, 0x4A3),
             (0x4AE, 0x4B3), (0x4B6, 0x4BB), (0x4C0, 0x4C0), (0x4D8, 0x4D9), (0x4E2, 0x4E3), (0x4E8, 0x4E9),
             (0x4EE, 0x4EF), (0x591, 0x5A1), (0x5A3, 0x5C4), (0x5D0, 0x5EA), (0x5F0, 0x5F4), (0x60C, 0x60F),
             (0x61B, 0x61B), (0x61F, 0x61F), (0x621, 0x63A), (0x640, 0x655), (0x660, 0x6FF), (0x900, 0x956),
             (0x958, 0x976), (0x979, 0x97F), (0xE01, 0xE3A), (0xE3F, 0xE5B), (0x2010, 0x2016), (0x2018, 0x2027),
             (0x2030, 0x2031), (0x2039, 0x203A), (0x2044, 0x2044), (0x2070, 0x2070), (0x2074, 0x2079),
             (0x207B, 0x207B), (0x2080, 0x2089), (0x20AC, 0x20AC), (0x2103, 0x2103), (0x2109, 0x2109),
             (0x2116, 0x2116), (0x2122, 0x2122), (0x2126, 0x2126), (0x2153, 0x215F), (0x2202, 0x2202),
             (0x2206, 0x2206), (0x220F, 0x220F), (0x2211, 0x2213), (0x2215, 0x2215), (0x2219, 0x221A),
             (0x221E, 0x221E), (0x222B, 0x222B), (0x2248, 0x2248), (0x2260, 0x2260), (0x2264, 0x2265),
             (0x2300, 0x2305), (0x2380, 0x238B), (0x25C4, 0x25C4), (0x25CA, 0x25CA), (0xFB01, 0xFB02),
             (0xFB50, 0xFBB1), (0xFBD3, 0xFBFF), (0xFC5E, 0xFC62), (0xFDF2, 0xFDF2), (0xFE70, 0xFE74),
             (0xFE76, 0xFEFC))


_WB_SUBSTITUTES = {"\u02bc": "\u2019"}


def wb_glyph(c):
    """True if the 6WB font draws the character."""
    code = ord(c)
    return any(first <= code <= last for first, last in WB_GLYPHS)


def font_text(value):
    """What the 6WB shows of a text: every character its font draws as it is (Cyrillic, Latin, Greek), the
    Ukrainian apostrophe U+02BC as U+2019; the rest (emoji, arrows, CJK) is left out, never '?'. Twin of
    font_text() in apps/playnav/src/pn_nav.c."""
    return "".join(c if wb_glyph(c) else _WB_SUBSTITUTES.get(c, "") for c in value)


def _wb16(value, limit=TEXT_LIMIT):
    """Encoding 00 within the 6WB font: UTF-16BE of font_text + 00 00, at most limit characters."""
    return b"\x00" + font_text(value)[:limit].encode("utf-16-be") + b"\x00\x00"


def _utf16(value, limit=TEXT_LIMIT):
    """Encoding 00: UTF-16BE + 00 00."""
    return b"\x00" + value[:limit].encode("utf-16-be") + b"\x00\x00"


def _scale(factor, dx=0.0, dy=0.0, ox=0.0, oy=0.0):
    """Point transform from the 6WB plane: ((x - ox) * factor + dx, (y - oy) * factor + dy)."""
    return lambda points: [(round(dx + (x - ox) * factor), round(dy + (y - oy) * factor)) for x, y in points]


def _fit(left, top, right, bottom):
    """Scale all arrows uniformly into the box, centred, keeping their relative size and position."""
    points = [p for arrow in ARROWS.values() for p in arrow]
    x0, x1 = min(x for x, _ in points), max(x for x, _ in points)
    y0, y1 = min(y for _, y in points), max(y for _, y in points)
    factor = min((right - left) / (x1 - x0), (bottom - top) / (y1 - y0))
    dx = left + ((right - left) - (x1 - x0) * factor) / 2
    dy = top + ((bottom - top) - (y1 - y0) * factor) / 2
    return _scale(factor, dx, dy, x0, y0)


@dataclass(frozen=True)
class Profile:
    """One display that shows the manoeuvre (cluster or HUD): its HUDTerminal handles and how it wants text and
    arrow points."""

    name: str
    instance: int
    area: int                  # whole nav area (SetVisibility)
    distance: int              # distance text
    street: int                # street text, 0 where the field is not known (6WA)
    unit: int                  # unit text
    plane: int                 # picture we draw into and show
    twin: int                  # double-buffer partner, kept hidden
    encode: Callable[[str], bytes]
    transform: Callable[[list], list]
    emulated: bool             # True if the emulated 6WB firmware understands it

    def text(self, handle, value, limit=TEXT_LIMIT):
        """The TextArea_SetText call that puts value into the text item handle, in this display's encoding."""
        # Decimal point, never comma: the 6WB distance font has no comma and the 6WA blanks the whole text.
        # Control characters are left out.
        value = "".join(c for c in str(value).replace(",", ".") if c >= " " and c != "\x7f" and c != "\ufffd")
        return hudterm.TEXTAREA_SET_TEXT, struct.pack(">H", handle) + self.encode(value, limit)

    def visibility(self, handle, on):
        return hudterm.SET_VISIBILITY, struct.pack(">HB", handle, 1 if on else 0)

    def street_sequence(self, street):
        """Show the street, clear it for an empty string or leave it untouched for None."""
        if not self.street or street is None:
            return []
        return [self.text(self.street, street), self.visibility(self.street, bool(street))]

    def show_sequence(self, arrow, distance, unit, street=None):
        """The messages that draw the arrow into the hidden plane, swap planes and show distance and unit."""
        points = self.transform(ARROWS[arrow])
        polygon = struct.pack(">HHBB", self.plane, 0, FILLED, len(points)) + b"".join(
            struct.pack(">hh", x, y) for x, y in points)
        return [(hudterm.REMOVE_ALL_ITEMS, struct.pack(">H", self.plane)),
                (hudterm.LINE_WIDTH, struct.pack(">HB", self.plane, 0)),
                (hudterm.FILL_COLOR, struct.pack(">HB", self.plane, WHITE)),
                (hudterm.IMAGE_ADD_POLYGON, polygon),
                (hudterm.SWITCH_VISIBILITY, struct.pack(">HH", self.twin, self.plane)),
                self.visibility(self.plane, True), self.visibility(self.twin, False),
                self.visibility(self.distance, True), self.visibility(self.unit, True),
                self.text(self.distance, distance),
                self.text(self.unit, unit, 8),
                self.visibility(self.area, True)] + self.street_sequence(street)

    def hide_sequence(self, street=False):
        return [self.visibility(self.area, False)] + self.street_sequence("" if street else None)


PROFILES = {
    "6wb": Profile("6wb", hudterm.CLUSTER, area=0x17, distance=0x1B, unit=0x1C, street=0x1A, plane=0x20, twin=0x1F,
                   encode=_wb16, transform=lambda points: list(points), emulated=True),
    "6wb-hud": Profile("6wb-hud", hudterm.HEAD_UP_DISPLAY, area=0x17, distance=0x1B, unit=0x1C, street=0x1A,
                       plane=0x20, twin=0x1F, encode=_wb16, transform=_scale(0.45, dx=10), emulated=True),
    "6wa": Profile("6wa", hudterm.CLUSTER, area=1, distance=3, unit=4, street=0, plane=5, twin=6,
                   encode=_utf16, transform=_fit(24, -6, 116, 86), emulated=False),
}

TARGETS = {
    "cluster": ("6wb",),
    "hud": ("6wb-hud",),
    "both": ("6wb", "6wb-hud"),
    "6wa": ("6wa",),
}


def profiles(target):
    if target not in TARGETS:
        raise ValueError(f"unknown target {target!r}, expected one of {', '.join(TARGETS)}")
    return [PROFILES[name] for name in TARGETS[target]]


def show_messages(arrow, distance, unit, target="both", street=None):
    """[(instance, function, data)] for one hint on every display of the target."""
    if arrow not in ARROWS:
        raise ValueError(f"unknown arrow {arrow!r}, expected one of {', '.join(ARROWS)}")
    return [(p.instance, fkt, data) for p in profiles(target)
            for fkt, data in p.show_sequence(arrow, distance, unit, street)]


def hide_messages(target="both", street=False):
    return [(p.instance, fkt, data) for p in profiles(target) for fkt, data in p.hide_sequence(street)]


def c_header():
    """The profiles with their arrows already transformed, as C tables for code that runs on the head unit."""
    names = list(ARROWS)
    most = max(len(points) for points in ARROWS.values())
    lines = ["/* pn_arrows.h - display profiles and arrow polygons of nbte.nav as C tables.",
             " * Generated: python3 -m nbte.nav c-header (nbte-sdk, nbte/nav.py)."
             " Do not edit; a host test compares. */",
             "#ifndef PN_ARROWS_H", "#define PN_ARROWS_H", "",
             "#define PN_ARROW_COUNT %d" % len(names), "#define PN_ARROW_POINTS %d" % most,
             "#define PN_PROFILE_COUNT %d" % len(PROFILES), "",
             "static const char *const pn_arrow_names[PN_ARROW_COUNT] = { %s };" % ", ".join(
                 '"%s"' % name for name in names), "",
             "struct pn_arrow { unsigned char count; short points[PN_ARROW_POINTS][2]; };",
             "struct pn_profile {", "    const char *name;",
             "    unsigned char instance, font;            /* UTF-16BE text; font 1: only what the 6WB draws */",
             "    unsigned short area, distance, unit, street, plane, twin;",
             "    struct pn_arrow arrows[PN_ARROW_COUNT];", "};", "",
             "static const struct pn_profile pn_profiles[PN_PROFILE_COUNT] = {"]
    glyphs = ["/* What the 6WB text font draws: code point ranges (first, last), see nbte.nav.WB_GLYPHS. */",
              "#define PN_WB_GLYPH_RANGES %d" % len(WB_GLYPHS),
              "static const unsigned short pn_wb_glyphs[PN_WB_GLYPH_RANGES][2] = {"]
    pairs = ["{0x%X, 0x%X}" % pair for pair in WB_GLYPHS]
    glyphs += ["    " + ", ".join(pairs[i:i + 6]) + "," for i in range(0, len(pairs), 6)] + ["};", ""]
    for profile in PROFILES.values():
        lines.append('    { "%s", %d, %d, 0x%X, 0x%X, 0x%X, 0x%X, 0x%X, 0x%X, {' % (
            profile.name, profile.instance, profile.encode is _wb16, profile.area, profile.distance, profile.unit,
            profile.street, profile.plane, profile.twin))
        for name in names:
            points = profile.transform(ARROWS[name])
            lines.append("        { %d, { %s } }," % (len(points), ", ".join("{%d, %d}" % point for point in points)))
        lines.append("    } },")
    lines += ["};", ""] + glyphs + ["/* Profiles of a target, by index into pn_profiles; -1 ends the list. */",
              "struct pn_target { const char *name; signed char profiles[PN_PROFILE_COUNT + 1]; };",
              "static const struct pn_target pn_targets[] = {"]
    order = list(PROFILES)
    for target, members in TARGETS.items():
        lines.append('    { "%s", { %s } },' % (target, ", ".join([str(order.index(m)) for m in members] + ["-1"])))
    lines += ["};", "#define PN_TARGET_COUNT %d" % len(TARGETS), "", "#endif", ""]
    return "\n".join(lines)


def show_args(args):
    """[ARROW [DISTANCE [UNIT [TARGET]]]] with defaults straight 300 m both."""
    return (list(args) + ["straight", "300", "m", "both"][len(args):])[:4]


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    command, rest = (args[0], args[1:]) if args else ("", [])
    if command == "dump":
        for instance, function, data in show_messages(*show_args(rest)):
            print(f"inst {instance} fkt {function:03X} {data.hex()}")
    elif command == "hudsend":
        print(hudterm.hudsend_command(show_messages(*show_args(rest))))
    elif command == "c-header":
        sys.stdout.write(c_header())
    elif command == "hudsend-hide":
        print(hudterm.hudsend_command(hide_messages(rest[0] if rest else "both")))
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
