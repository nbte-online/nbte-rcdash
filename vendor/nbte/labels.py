"""labels - does a text fit a row of a stock label screen (a plugin hmiState with <label> components)?

Measured in the emulator (ID6 light theme, 1440 x 540, docs/img/netlink-screen-0.1.2.png): a label is drawn with
the HMI light font at 40 px, starts at x = 202 and is clipped (with a short fade) at x = 859, so about 657 px
are readable; the widest text seen whole is 658 px by the sum of its character widths (no kerning), which is
what width() returns. That is about 33 characters of ordinary text, 16 capital W or 45 narrow characters, so the
width is measured, not the count.
The screen shows 6 rows. The controller scrolls only to rows the cursor can stop on, so labels below the sixth row
are seen only when a button follows them; one label after the last button is still shown (measured on the
screens of HeroSwap and RCBridge).

  python3 -m nbte.labels APP.xml...     label texts that would be clipped, rows that cannot be scrolled to and
                                        component ids used twice (exit status 1 if any)

The character widths come from the HMI font (work/fonts, devtools/tilesim/tilesim.py fonts) and are kept in
work/fonts/label-advances.json, so measuring needs no Pillow afterwards. Both are local development files.
"""
import json
import os
import subprocess
import sys
import xml.etree.ElementTree as ElementTree

from nbte import tilesim

FONT_PX = 40
ROOM_PX = 658
ROWS_PER_SCREEN = 6
ADVANCES = os.path.join(tilesim.FONT_DIR, "label-advances.json")
VENV_PYTHON = os.path.join(tilesim.ROOT, "work", "venv", "bin", "python")
MEASURED = [chr(code) for code in range(0x20, 0x250)] + [chr(code) for code in range(0x400, 0x460)]
_advances = None


def write_advances():
    """Measures the characters with Pillow (needs the fonts) and stores their widths."""
    tilesim.require_pillow()
    font = tilesim.font(tilesim.LIGHT, FONT_PX)
    advances = {char: font.getlength(char) for char in MEASURED if char.isprintable()}
    with open(ADVANCES + ".part", "w") as target:
        json.dump(advances, target)
    os.replace(ADVANCES + ".part", ADVANCES)


def available():
    """True when label texts can be measured here (makes the width table on first use)."""
    global _advances
    if _advances is None and not os.path.exists(ADVANCES) and tilesim.have_fonts():
        if tilesim.Image is not None:
            write_advances()
        elif os.path.exists(VENV_PYTHON):
            subprocess.run([VENV_PYTHON, "-m", "nbte.labels", "--advances"], check=False,
                           cwd=tilesim.SDK_DIR)
    if _advances is None and os.path.exists(ADVANCES):
        with open(ADVANCES) as source:
            _advances = json.load(source)
    return _advances is not None


def width(text):
    """Width in screen pixels of a label text; a character outside the table counts as the widest one."""
    if not available():
        sys.exit("no %s: get the HMI fonts (devtools/tilesim/tilesim.py fonts) and Pillow in work/venv" % ADVANCES)
    widest = _advances["W"]
    return sum(_advances.get(char, widest) for char in text.rstrip())


def fits(text):
    return width(text) <= ROOM_PX


def static_labels(xml_path):
    """(state title, label text) for every label of the app XML that shows a fixed text."""
    for state in ElementTree.parse(xml_path).getroot().iter("hmiState"):
        for label in state.iter("label"):
            if label.get("text", "").strip():
                yield state.get("text", ""), label.get("text")


def clipped(xml_path):
    """(state title, text, width) of the labels whose text does not fit."""
    return [(state, text, round(width(text))) for state, text in static_labels(xml_path) if not fits(text)]


TAIL_ROWS = 1                           # labels shown below the last row the cursor stops on (a version line)


def hidden_rows(xml_path):
    """(state title, label text) of the rows that are below the screen with nothing to scroll to after them."""
    hidden = []
    for state in ElementTree.parse(xml_path).getroot().iter("hmiState"):
        rows = list(state.iterfind("components/*"))
        stops = [index for index, row in enumerate(rows) if row.tag != "label"]
        last_seen = max(stops[-1] + TAIL_ROWS if stops else 0, ROWS_PER_SCREEN - 1)
        hidden += [(state.get("text", ""), row.get("text", "")) for row in rows[last_seen + 1:]]
    return hidden


MAX_TEXT_BEFORE_BUTTON = 3              # text rows above the first button of a screen that scrolls


def list_rows(state):
    """The components of a screen that take a list row: the ones placed by coordinates are drawn over the list."""
    return [row for row in state.iterfind("components/*")
            if row.tag != "image" and row.find("properties/property[@id='20']") is None]


def buried_buttons(xml_path):
    """(state title, text rows above the first button) of the screens that open as a wall of text.

    The rule of our apps: a screen opens with its buttons in sight. One summary line may stand above them; the rest
    of the status belongs behind a "Status" button. A screen breaks the rule when its first button is below the
    first screenful, or when the screen scrolls and more than MAX_TEXT_BEFORE_BUTTON text rows come first.
    """
    buried = []
    for state in ElementTree.parse(xml_path).getroot().iter("hmiState"):
        rows = list_rows(state)
        stops = [index for index, row in enumerate(rows) if row.tag != "label"]
        if not stops:
            continue
        scrolls = len(rows) > ROWS_PER_SCREEN
        if stops[0] >= ROWS_PER_SCREEN or (scrolls and stops[0] > MAX_TEXT_BEFORE_BUTTON):
            buried.append((state.get("text", ""), stops[0]))
    return buried


def repeated_ids(xml_path):
    """Component ids used twice in the app XML: the HMI then drops one of the two components without a word."""
    seen, repeated = set(), []
    for component in ElementTree.parse(xml_path).getroot().iterfind(".//components/*"):
        ident = component.get("id")
        if ident in seen:
            repeated.append(ident)
        seen.add(ident)
    return repeated


def main(argv):
    if not argv:
        sys.exit(__doc__)
    if argv == ["--advances"]:
        write_advances()
        return
    failed = False
    for path in argv:
        for state, text, pixels in clipped(path):
            failed = True
            print("%s: %s: %d px > %d: %s" % (path, state, pixels, ROOM_PX, text))
        for state, text in hidden_rows(path):
            failed = True
            print("%s: %s: below the screen, cannot be scrolled to: %s" % (path, state, text))
        for state, text_rows in buried_buttons(path):
            failed = True
            print("%s: %s: %d text rows above the first button: keep one summary line, move the rest behind a "
                  "\"Status\" button" % (path, state, text_rows))
        for ident in repeated_ids(path):
            failed = True
            print("%s: component id %s is used twice" % (path, ident))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main(sys.argv[1:])
