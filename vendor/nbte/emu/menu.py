"""Walking HMI menus in the emulator without counting on timing: every controller step waits for the screen.

Menus remember their cursor, do not wrap, and drop wheel steps that arrive too fast, so a fixed step list ends up
somewhere else every other time. Here a list is first wound to its top (wheel up until the screen stops changing)
and every step down has to change the screen before the next one is sent. A step that changed nothing is sent
once more before the list is taken as ended: the HMI drops a wheel step now and then.

    from nbte.emu import menu
    with menu.Walker() as walk:
        walk.open("m", 4, 1, 1)      # main menu > 5th tile > 2nd entry > 2nd entry
        frame = walk.frame()         # (width, height, mode, pixels)

Entries are counted from 0 over the rows the cursor can stop on (titles and greyed rows do not count). The path is
by position, so it holds for one HMI language/coding; a wrong count fails loudly when a list is shorter than asked.

An app of ours needs no path: walk.open("app", "HeroSwap") asks UiLab, the emulator's lab app, to open its screen the
way the Apps list does (NBTE_OPEN_SCREEN), whatever the coding, the language and the set of installed apps are.
"""
import shutil
import sys
import tempfile
import time

from nbte import png
from nbte.emu import guest, tiles

STEP_TIMEOUT_S = 2.5                    # a wheel step has moved the cursor by then
OPEN_APP_TIMEOUT_S = 12                 # UiLab looks for a request twice a second, the screen then fills
REQUEST_FILE = "/dev/shmem/uilab-notify"
UILAB_LOG = "/dev/shmem/uilab.log"
APP = "app"                             # first word of a path that names an app instead of a key
HOME_KEY = "m"
WIND_LIMIT = 40                         # steps up before a list is taken for endless


class Walker:
    """Walks the HMI menus by position; every step waits until the screen changed and settled, so it does not
    depend on timing. Use it as a context manager: it keeps its frames in a scratch folder."""

    def __init__(self, scratch_root=None):
        self.scratch = tempfile.mkdtemp(dir=scratch_root)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        shutil.rmtree(self.scratch, ignore_errors=True)

    def frame(self):
        """The screen once it stopped changing."""
        return tiles.settled(self.scratch)

    def step(self, input_step):
        """Sends one controller step; True if the screen changed."""
        before = self.frame()
        tiles.drive(input_step)
        deadline = time.time() + STEP_TIMEOUT_S
        while time.time() < deadline:
            time.sleep(0.2)
            if tiles.changed_slot(before, tiles.grab(self.scratch)) is not None:
                return True
        return False

    def move(self, input_step):
        """One wheel step; False only when the screen stayed the same twice (the HMI drops a step now and then)."""
        return self.step(input_step) or self.step(input_step)

    def wind_up(self):
        """Puts the cursor on the first entry of the list (or the first tile of the main menu)."""
        for _ in range(WIND_LIMIT):
            if not self.move("wheel:up"):
                return
        sys.exit("the list still moves after %d steps up" % WIND_LIMIT)

    def count(self):
        """Number of entries the cursor can stop on in the list on screen; the cursor ends on the last one."""
        self.wind_up()
        entries = 1
        while entries < WIND_LIMIT and self.move("wheel:down"):
            entries += 1
        return entries

    def choose(self, entry):
        """Presses the entry with this index in the list on screen."""
        self.wind_up()
        for done in range(entry):
            if not self.move("wheel:down"):
                sys.exit("the list ends after entry %d, entry %d was asked for" % (done, entry))
        tiles.drive("key:ret")
        self.frame()

    def open_app(self, plugin):
        """Shows the main screen of one of our apps (its plugin folder name), from the main menu."""
        tiles.go_home(self.scratch)
        before = self.frame()
        guest.ssh(": > %s; echo 'app %s' > %s" % (UILAB_LOG, plugin, REQUEST_FILE), capture=True)
        deadline, answer = time.time() + OPEN_APP_TIMEOUT_S, ""
        while time.time() < deadline and not answer.strip():   # home redraws by itself: answer first
            time.sleep(0.4)
            answer = guest.ssh("grep '^.*app %s -> ' %s" % (plugin, UILAB_LOG), capture=True).stdout or ""
        while time.time() < deadline and tiles.changed_slot(before, tiles.grab(self.scratch)) is None:
            time.sleep(0.4)
        if not answer.strip().endswith("-> 1"):
            sys.exit("%s did not open: %s" % (plugin, answer.strip() or "UiLab 0.2.17 or later is not loaded"))
        self.frame()

    def open(self, key, *entries):
        """Presses a key (m = main menu, o = options) and then one entry per list on the way; ("app", plugin) opens
        an app of ours instead."""
        if key == APP:
            self.open_app(entries[0])
            return
        if key == HOME_KEY:
            tiles.go_home(self.scratch)
        else:
            tiles.drive("key:%s" % key)
        self.frame()
        for entry in entries:
            self.choose(entry)


def main(argv):
    """menu.py KEY ENTRY... [--out FILE.png]: walks the path and saves the screen it ends on."""
    out = None
    if "--out" in argv:
        at = argv.index("--out")
        out = argv[at + 1]
        argv = argv[:at] + argv[at + 2:]
    if not argv:
        sys.exit(main.__doc__)
    with Walker() as walk:
        walk.open(argv[0], *[int(entry) for entry in argv[1:]])
        if out:
            width, height, mode, pixels = walk.frame()
            tiles.save(out, png.encode(width, height, pixels, mode))


if __name__ == "__main__":
    main(sys.argv[1:])
