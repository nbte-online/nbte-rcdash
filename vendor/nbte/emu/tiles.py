"""Review of main-menu tiles in the emulator: put a state into the guest, take the picture of the tile that changed.

An app's review tool gives the states and a function that applies one state in the guest; this module opens the
guest session, watches the HMI screen for the tile slot that changes, crops it and builds contact sheets, and
compares a sheet with a golden one. apps/weather/tools/tile_review.py is the model user:

    from nbte.emu import tiles
    tiles.review(cases, apply, restore=restore, out="sheet.png")            # one tile per case, on one sheet
    tiles.show(case, apply, out="tile.png")                                 # one case, left on screen

apply(guest, case) and restore(guest) call guest.run(shell_script). A case that draws the same tile as the one on
screen changes nothing and is reported as an error. The HMI must show the main menu with the app's tile visible:

    tiles.bring(apply, probes, accept=is_my_tile, hint=8)                   # finds the tile, picks the pad if needed

bring() looks for the tile by its effect (a probe case changes it), so it does not depend on where the tile or the
pad's entry in Options > Contents of main menu sits; the emulator forgets the chosen pad on every restart.
"""
import os
import subprocess
import sys
import tempfile
import threading
import time

from nbte import png
from nbte.emu import guest as guest_shell
from nbte.emu import frames, qmp, runs

# main-menu tiles on the 1440 x 540 screen (ID6 light); the changed slot is found by watching the screen
TILE_LEFT, TILE_PITCH, TILE_WIDTH, TILE_MARGIN = 105, 424, 375, 10
TILE_TOP, TILE_BOTTOM = 54, 516
COLUMNS = 4
CHANGE_TIMEOUT_S = 12
SETTLE_TIMEOUT_S = 15
PROBE_TIMEOUT_S = 8                     # an app that polls its state every 5 s still answers in time
MENU_SCROLLS = (0, 3)                   # wheel detents from the first tile that put every tile on screen once
HOME = "key:m wait:2"                   # on the main menu itself the same key opens an overview: see go_home
TITLE_TOP, TITLE_BOTTOM = 66, 130       # the tiles' title bars; the overview's small tiles start lower
TITLE_BRIGHT = 100                      # white title text is far above it, the empty background far below
# Lists open with the cursor where it was left and do not wrap: wind up to the top, then count down.
TO_TOP = " wheel:up" * 14 + " wait:1"
CONTENTS_MENU = "key:o wait:3" + TO_TOP + " wheel:down wheel:down wait:1 key:ret wait:3" + TO_TOP
CONTENTS_ENTRIES = 12                   # entries of Options > Contents of main menu that are tried
GUEST_TIMEOUT_S = 25
DRIVE_TIMEOUT_S = 90                    # the longest step list (a menu path with its waits) takes about 20 s
CHECK_CHANNEL_SLACK = 24                # a pixel differs when a channel is further apart than this
CHECK_MAX_DIFFERENT = 0.002             # share of differing pixels that still counts as the same sheet


class Guest:
    """One SSH session into the emulator guest: a login costs seconds, a command in an open session does not."""

    DONE = "tile-review-done"

    def __init__(self):
        self.scratch = tempfile.TemporaryDirectory()
        askpass = os.path.join(self.scratch.name, "askpass")
        with open(askpass, "w") as script:
            script.write("#!/bin/sh\necho '%s'\n" % guest_shell.ROOT_PASSWORD)
        os.chmod(askpass, 0o700)
        env = dict(os.environ, SSH_ASKPASS=askpass, SSH_ASKPASS_REQUIRE="force",
                   DISPLAY=os.environ.get("DISPLAY", ":0"))
        self.ssh = subprocess.Popen(["ssh", *guest_shell.SSH_OPTIONS, "root@127.0.0.1", "sh"], env=env,
                                    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

    def run(self, script, failed=None):
        """Runs a shell script in the guest; exits when it fails, with the message `failed` when one is given."""
        watchdog = threading.Timer(GUEST_TIMEOUT_S, self.ssh.kill)          # a hung guest never answers
        watchdog.start()
        try:
            self.ssh.stdin.write(("%s\necho %s $?\n" % (script, self.DONE)).encode())
            self.ssh.stdin.flush()
            for line in self.ssh.stdout:
                words = line.decode(errors="replace").split()
                if words[:1] == [self.DONE]:
                    if words[1:] != ["0"]:
                        sys.exit(failed or "guest: failed: %s" % script)
                    return
        except BrokenPipeError:
            pass
        finally:
            watchdog.cancel()
        sys.exit("guest: no answer over SSH in %d s (emulator up and not hung? `python3 -m nbte.emu.guest enable` "
                 "done?)" % GUEST_TIMEOUT_S)

    def close(self):
        self.ssh.stdin.close()
        self.ssh.wait(timeout=20)
        self.scratch.cleanup()


def screendump(path):
    """Writes the head unit's QEMU display to `path` as PNG."""
    run = runs.require(runs.head_unit_run(), "head unit")
    try:
        qmp.command(run / "qmp.sock", "screendump", filename=path, format="png")
    except qmp.QmpError as error:
        sys.exit(str(error))


def grab(scratch):
    """The HMI screen as (width, height, "rgb", pixels): idrive-web's frame, which has our own windows (Telegram,
    Browser, EngineMon) over the HMI as the car shows them; the bare QEMU display when idrive-web is not running."""
    try:
        width, height, pixels, mode = frames.grab("hmi")
    except (OSError, RuntimeError):
        path = os.path.join(scratch, "frame.png")
        screendump(path)
        with open(path, "rb") as frame:
            width, height, mode, pixels = png.decode(frame.read())
    if mode == "rgba":
        pixels = bytearray(pixels)
        del pixels[3::4]
    return width, height, "rgb", bytes(pixels)


def changed_slot(before, after):
    """Index of the tile slot holding most of the pixels that differ below the status bar, or None.

    Only slots that are on screen as a whole count: the cut-off neighbour at the edge changes on its own."""
    width, height, mode, old = before
    new = after[3]
    if old == new:
        return None
    channels = 4 if mode == "rgba" else 3
    stride = width * channels
    counts = {}
    for y in range(TILE_TOP, TILE_BOTTOM, 4):
        row_old = old[y * stride:(y + 1) * stride]
        row_new = new[y * stride:(y + 1) * stride]
        if row_old == row_new:
            continue
        for x in range(0, width, 4):
            if row_old[x * channels:(x + 1) * channels] != row_new[x * channels:(x + 1) * channels]:
                slot = (x - TILE_LEFT) // TILE_PITCH
                if 0 <= TILE_LEFT + slot * TILE_PITCH <= width - TILE_WIDTH:
                    counts[slot] = counts.get(slot, 0) + 1
    return max(counts, key=counts.get) if counts else None


def crop_slot(frame, slot):
    """The part of a main-menu frame that holds the tile in this slot, with a margin."""
    width, _, mode, pixels = frame
    left = max(0, TILE_LEFT + slot * TILE_PITCH - TILE_MARGIN)
    right = min(width, left + TILE_WIDTH + 2 * TILE_MARGIN)
    return png.crop(width, pixels, (left, TILE_TOP, right, TILE_BOTTOM), mode)


def wait_for_change(scratch, before, required=True, timeout=CHANGE_TIMEOUT_S):
    """(frame, slot) once a tile changed and settled. When nothing changes the tile is not on screen: exits, or
    returns None if the change is not required."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        time.sleep(0.4)
        slot = changed_slot(before, grab(scratch))
        if slot is not None:
            time.sleep(0.7)                                                 # let a cross-fade finish
            return grab(scratch), slot
    if not required:
        return None
    sys.exit("no tile changed in %d s: the app's tile must be on screen (the review tool's `bring` command, or by "
             "hand: main menu, pad picked in Options > Contents of main menu)" % timeout)


def drive(steps):
    """Controller input for the HMI, in the step language of the emulator's tools/hmi-drive.py."""
    try:
        done = subprocess.run([sys.executable, str(runs.BIMMULATOR / "tools" / "hmi-drive.py"), *steps.split()],
                              capture_output=True, text=True, timeout=DRIVE_TIMEOUT_S)
    except subprocess.TimeoutExpired:
        sys.exit("hmi-drive did not finish in %d s: %s" % (DRIVE_TIMEOUT_S, steps))
    if done.returncode:
        sys.exit("hmi-drive failed: %s" % (done.stderr.strip() or done.stdout.strip()))


def titles_shown(frame):
    """True when the main menu's title bars are where the full-size tiles have them."""
    width, _, _, pixels = frame
    stride = width * 3
    return any(max(pixels[y * stride + TILE_LEFT * 3:(y + 1) * stride - TILE_LEFT * 3]) > TITLE_BRIGHT
               for y in range(TITLE_TOP, TITLE_BOTTOM, 4))


def go_home(scratch):
    """Shows the first page of the main menu. Pressed there already, the menu key opens an overview with small tiles
    that closes by itself later: a tile found in it is gone in the next picture, so it is closed at once."""
    drive(HOME)
    if not titles_shown(grab(scratch)):
        drive(HOME)


def settled(scratch):
    """The screen once nothing moves below the status bar (a menu animation would pass for a tile's answer)."""
    frame = grab(scratch)
    deadline = time.time() + SETTLE_TIMEOUT_S
    while time.time() < deadline:
        time.sleep(0.5)
        later = grab(scratch)
        if changed_slot(frame, later) is None:
            return later
        frame = later
    sys.exit("the screen keeps changing for %d s: is something animated on the main menu?" % SETTLE_TIMEOUT_S)


def probe(guest, apply, cases, scratch):
    """Applies the two probe cases one after the other; the picture of the tile that answered the second, or None.
    Two cases, because the first may be what the tile shows already."""
    before = settled(scratch)
    apply(guest, cases[0])
    answered = wait_for_change(scratch, before, required=False, timeout=PROBE_TIMEOUT_S)
    before = answered[0] if answered else before
    apply(guest, cases[1])
    answered = wait_for_change(scratch, before, required=False, timeout=PROBE_TIMEOUT_S)
    return crop_slot(*answered) if answered else None


def find(guest, apply, cases, scratch, accept=None):
    """Scrolls the main menu until a tile answers the probe (and accept(tile) holds); the tile stays on screen."""
    scrolled = 0
    go_home(scratch)
    for scroll in MENU_SCROLLS:
        if scroll > scrolled:
            drive(" ".join(["wheel:down"] * (scroll - scrolled)) + " wait:2")
            scrolled = scroll
        tile = probe(guest, apply, cases, scratch)
        if tile and (accept is None or accept(tile)):
            return True
    return False


def nearest_first(hint, count):
    """0 .. count-1 ordered by distance from hint."""
    return sorted(range(count), key=lambda index: (abs(index - hint), index))


def bring(apply, probes, accept=None, hint=0, scratch_root=None):
    """Leaves the main menu on screen with the app's tile visible; picks the pad in Options > Contents of main menu
    when no tile answers. probes: two cases that draw different tiles. accept(tile) tells the wanted pad from other
    pads of the app; it gets the tile drawn for probes[1] (width, height, rgb pixels).
    hint: where the pad's entry is expected in the contents list; entries are tried nearest first. Trying an entry
    selects it, so a wrong try changes the content of some tile until the emulator restarts."""
    guest = Guest()
    with tempfile.TemporaryDirectory(dir=scratch_root) as scratch:
        found = find(guest, apply, probes, scratch, accept)
        for entry in ([] if found else nearest_first(hint, CONTENTS_ENTRIES)):
            go_home(scratch)
            drive(CONTENTS_MENU + " wheel:down" * entry + " wait:1 key:ret wait:2")
            if find(guest, apply, probes, scratch, accept):
                print("picked entry %d of Options > Contents of main menu" % entry)
                found = True
                break
    guest.close()
    if not found:
        sys.exit("no tile answers: is the app loaded, and does its pad show up in Options > Contents of main menu?")


def sheet(tiles):
    """PNG of the tiles (width, height, rgb pixels), row by row, COLUMNS per row."""
    width, height = tiles[0][0], tiles[0][1]
    rows = (len(tiles) + COLUMNS - 1) // COLUMNS
    stride = width * 3
    blank = bytes(stride)
    out = []
    for row in range(rows):
        cells = tiles[row * COLUMNS:(row + 1) * COLUMNS]
        for y in range(height):
            for column in range(COLUMNS):
                out.append(cells[column][2][y * stride:(y + 1) * stride] if column < len(cells) else blank)
    return png.encode(width * COLUMNS, height * rows, b"".join(out))


def save(path, data):
    with open(path, "wb") as target:
        target.write(data)
    print(path)


def ignored_pixels(width, height, boxes):
    """Pixel indexes (y * width + x) inside the boxes (x0, y0, x1, y1); x1 and y1 are not part of a box."""
    return {y * width + x for x0, y0, x1, y1 in boxes
            for y in range(max(0, y0), min(height, y1)) for x in range(max(0, x0), min(width, x1))}


def different_share(first, second, ignore=()):
    """Share of pixels that differ visibly between two decoded pictures; 1.0 when the sizes differ.

    Pixels inside the `ignore` boxes (x0, y0, x1, y1) are left out of both the count and the total, so a
    region that changes on purpose (a version label) does not make the sheet differ."""
    if first[:3] != second[:3]:
        return 1.0
    width, height = first[0], first[1]
    step = len(first[3]) // (width * height)
    skipped = ignored_pixels(width, height, ignore)
    different = compared = 0
    for index, at in enumerate(range(0, len(first[3]), step)):
        if index in skipped:
            continue
        compared += 1
        a, b = first[3][at:at + 3], second[3][at:at + 3]
        if a != b and max(abs(x - y) for x, y in zip(a, b)) > CHECK_CHANNEL_SLACK:
            different += 1
    return different / compared if compared else 0.0


def page_shares(first, second, ignore=(), page_height=None):
    """different_share of every page of two columns of pages (the whole picture is one page without page_height)."""
    if first[:3] != second[:3]:
        return [1.0]
    width, height, mode = first[:3]
    page_height = page_height or height
    stride = len(first[3]) // height
    shares = []
    for top in range(0, height, page_height):
        rows = min(page_height, height - top)
        cut = [(width, rows, mode, picture[3][top * stride:(top + rows) * stride]) for picture in (first, second)]
        shares.append(different_share(*cut, [(x0, y0 - top, x1, y1 - top) for x0, y0, x1, y1 in ignore]))
    return shares


def check(data, golden, rejected, ignore=(), page_height=None):
    """Compares a sheet with the golden one; on a visible difference saves it as `rejected` and exits.

    `ignore` boxes (x0, y0, x1, y1) in sheet pixels are not compared (see different_share). With page_height the
    sheet is a column of pages and each has to match by itself: a changed line is lost in the pixels of 12 pages."""
    with open(golden, "rb") as source:
        shares = page_shares(png.decode(source.read()), png.decode(data), ignore, page_height)
    share = max(shares)
    if share <= CHECK_MAX_DIFFERENT:
        print("same as %s (%.2f %% of pixels differ)" % (golden, share * 100))
        return
    save(rejected, data)
    pages = ", ".join(str(number) for number, one in enumerate(shares, 1) if one > CHECK_MAX_DIFFERENT)
    sys.exit("differs from %s: %.2f %% of pixels%s" % (golden, share * 100, ", page " + pages if page_height else ""))


def describe(case):
    return " ".join("%s=%s" % item for item in case.items()) if isinstance(case, dict) else str(case)


def review(cases, apply, out, restore=None, golden=None, scratch_root=None):
    """One tile per case on a sheet: saved to `out`, or compared with `golden` (then `out` gets a rejected sheet)."""
    tiles = []
    guest = Guest()
    with tempfile.TemporaryDirectory(dir=scratch_root) as scratch:
        frame = grab(scratch)
        for index, case in enumerate(cases):
            apply(guest, case)
            frame, slot = wait_for_change(scratch, frame)
            tiles.append(crop_slot(frame, slot))
            print("%2d  %s" % (index + 1, describe(case)))
        if restore:
            # The app's real content comes back a few seconds later; a review started meanwhile would take it for
            # its first case.
            restore(guest)
            wait_for_change(scratch, frame, required=False)
    guest.close()
    if golden:
        check(sheet(tiles), golden, out)
    else:
        save(out, sheet(tiles))


def show(case, apply, out, scratch_root=None):
    """One case, left on screen; the picture is the tile alone."""
    guest = Guest()
    with tempfile.TemporaryDirectory(dir=scratch_root) as scratch:
        before = grab(scratch)
        apply(guest, case)
        frame, slot = wait_for_change(scratch, before)
    guest.close()
    save(out, png.encode(*crop_slot(frame, slot)))
