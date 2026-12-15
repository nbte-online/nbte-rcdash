"""Review of an app's own screens in the emulator: put a state into the guest, open the screen, keep the picture.

The app opens its screen itself when asked (apps/sdk/nbte_dev.hpp: a request file and a <focusEvent> whose target
is the hmiState), so no menu has to be walked. The review tool gives the cases and two functions:

    from nbte.emu import screens
    screens.review(cases, apply, open_screen, out="sheet.png")              # one screen per case, top to bottom
    screens.review(cases, apply, open_screen, out="new.png", golden="docs/img/screen.png")

apply(guest, case) and open_screen(guest) call guest.run(shell_script). The status bar is left out of the picture:
its clock would differ on every run. The main menu is on screen again afterwards.

An app whose screen shows the lines of a text file that its daemon writes (RCDash, NetLink: <state>/screen.txt, the
daemon stops writing while <state>/hold exists) needs only the texts:

    screens.text_review("/dev/shmem/rcdash", [("live", "Delta -0.42\nLap 5\n"), ...], out, golden)
    screens.text_review_main(argv, "/dev/shmem/rcdash", texts, "rcdash-screen", work)   # --out / --check command line

An app that cannot open its screen itself (no idle poll for the request file) is reviewed through the menus: one
picture per page, a page being a menu path and the controller steps after it (nbte/emu/menu.py):

    pages = [("main", ("m", 4, 8), (screens.TOP,)), ("usb list", None, ("key:ret",)), ("preview", None, ("key:ret",))]
    screens.menu_review_main(argv, pages, "heroswap-screen", work)                      # --out / --check command line

A part of the screen that shows data changing on purpose (an app's version label) is left out of the comparison
with "--ignore x0,y0,x1,y1" on the command line (picture pixels, the status bar not counted); it can be repeated.

The HMI remembers the cursor of every screen, so a page whose steps count rows starts with screens.TOP. A page
without a path goes on from the page before it (a walk from the main menu costs about a minute). The paths
are by position: they hold for one HMI language and one set of installed apps.
"""
import os
import tempfile
import time

from nbte import png
from nbte.emu import menu, tiles

TOP = "top"                             # page step: wind the cursor to the first row (the HMI remembers it per screen)
PAGE_WAIT_S = 4                         # an app's helper has answered and the labels are filled by then
OPEN_TIMEOUT_S = 12                     # an app that polls every 5 s has opened and filled its screen by then
SCREEN_TOP = tiles.TILE_TOP             # first row below the status bar


def below_status_bar(frame):
    """(width, height, rgb pixels) of the screen without the status bar."""
    width, height, mode, pixels = frame
    return png.crop(width, pixels, (0, SCREEN_TOP, width, height), mode)


def column(pictures):
    """PNG of equally wide pictures (width, height, rgb pixels) one under the other."""
    width = pictures[0][0]
    return png.encode(width, sum(picture[1] for picture in pictures), b"".join(picture[2] for picture in pictures))


def shown(guest, case, apply, open_screen, scratch):
    """The screen after the case was applied and the app asked to show it, once it stopped changing."""
    before = tiles.settled(scratch)
    apply(guest, case)
    open_screen(guest)
    deadline = time.time() + OPEN_TIMEOUT_S
    while time.time() < deadline and tiles.changed_slot(before, tiles.grab(scratch)) is None:
        time.sleep(0.4)
    time.sleep(OPEN_TIMEOUT_S / 2)                                          # the case may arrive a poll later
    return tiles.settled(scratch)


def sheet_boxes(boxes, pictures):
    """The picture boxes (x0, y0, x1, y1) moved to every picture of the column (pictures are equally high)."""
    height = pictures[0][1]
    return [(x0, y0 + index * height, x1, y1 + index * height)
            for index in range(len(pictures)) for x0, y0, x1, y1 in boxes]


def compare_or_save(pictures, out, golden, ignore):
    """Saves the column to `out`, or compares it with `golden` leaving the `ignore` boxes out."""
    if golden:
        tiles.check(column(pictures), golden, out, ignore=sheet_boxes(ignore, pictures))
    else:
        tiles.save(out, column(pictures))


def review(cases, apply, open_screen, out, golden=None, scratch_root=None, ignore=()):
    """One screen per case in a column: saved to `out`, or compared with `golden` (then `out` gets a rejected one).

    `ignore` boxes (x0, y0, x1, y1) in picture pixels are left out of the comparison, e.g. the version label."""
    pictures = []
    guest = tiles.Guest()
    with tempfile.TemporaryDirectory(dir=scratch_root) as scratch:
        for index, case in enumerate(cases):
            pictures.append(below_status_bar(shown(guest, case, apply, open_screen, scratch)))
            print("%2d  %s" % (index + 1, tiles.describe(case)))
    guest.close()
    tiles.drive(tiles.HOME)
    compare_or_save(pictures, out, golden, ignore)


def write_text(guest, path, text):
    """Built-in echo only: the head unit has no printf and /dev/shmem cannot rename over an existing file."""
    lines = "; ".join("echo '%s'" % line.replace("'", "'\\''") for line in text.splitlines())
    guest.run("{ %s; } > %s" % (lines, path))


def text_review(state_dir, texts, out, golden=None, scratch_root=None, ignore=()):
    """Sheet of the screen for (name, screen text) or (name, screen text, request file) entries; the request file
    names the screen the app shows ("open" when left out). The app's daemon is on hold meanwhile."""
    entries = {entry[0]: (entry[1], entry[2] if len(entry) > 2 else "open") for entry in texts}
    request = []                                                            # of the case applied last

    def apply(guest, case):
        text, name = entries[case["state"]]
        request[:] = [name]
        write_text(guest, state_dir + "/screen.txt", text)

    guest = tiles.Guest()
    guest.run("mkdir -p %s; : > %s/hold" % (state_dir, state_dir))
    try:
        review([{"state": entry[0]} for entry in texts], apply,
               lambda guest: guest.run(": > %s/%s" % (state_dir, request[0])), out, golden=golden,
               scratch_root=scratch_root, ignore=ignore)
    finally:
        guest.run("rm -f %s/hold" % state_dir)
        guest.close()


def ignore_boxes(argv):
    """The boxes of every "--ignore x0,y0,x1,y1" of a review command line (picture pixels, x1 and y1 excluded).

    A region that is drawn from data that changes on purpose (the version label of an app) is given here, so
    a new version does not fail the check; every other pixel is still compared."""
    boxes = []
    for at, word in enumerate(argv[:-1]):
        if word == "--ignore":
            boxes.append(tuple(int(value) for value in argv[at + 1].split(",")))
    return boxes


def review_files(argv, name, work):
    """(out, golden) of a review command line: [--out FILE.png] [--check GOLDEN.png]; default work/<name>.png."""
    out, golden = os.path.join(work, name + ".png"), None
    if "--out" in argv:
        out = os.path.abspath(argv[argv.index("--out") + 1])
    if "--check" in argv:
        golden = os.path.abspath(argv[argv.index("--check") + 1])
        out = os.path.join(work, name + ".new.png")
    return out, golden


def menu_review(pages, out, golden=None, scratch_root=None, ignore=()):
    """One screen per (name, menu path or None, steps after it) in a column: saved to `out` or compared with
    `golden`, leaving the `ignore` boxes out (see review)."""
    pictures = []
    with menu.Walker(scratch_root=scratch_root) as walk:
        for index, (name, path, steps) in enumerate(pages):
            if path:
                walk.open(*path)
            for step in steps:
                if step == TOP:
                    walk.wind_up()
                else:
                    walk.step(step)
            time.sleep(PAGE_WAIT_S)
            pictures.append(below_status_bar(walk.frame()))
            print("%2d  %s" % (index + 1, name))
    tiles.drive(tiles.HOME)
    compare_or_save(pictures, out, golden, ignore)


def menu_review_main(argv, pages, name, work):
    """Command line of a review through the menus: [--out FILE.png] [--check GOLDEN.png] [--ignore x0,y0,x1,y1]."""
    out, golden = review_files(argv, name, work)
    menu_review(pages, out, golden=golden, scratch_root=work, ignore=ignore_boxes(argv))


def text_review_main(argv, state_dir, texts, name, work):
    """Command line of an app's screen review: [--out FILE.png] [--check GOLDEN.png] [--ignore x0,y0,x1,y1]."""
    out, golden = review_files(argv, name, work)
    text_review(state_dir, texts, out, golden=golden, scratch_root=work, ignore=ignore_boxes(argv))
