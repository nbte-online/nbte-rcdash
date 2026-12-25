"""Pop-up notifications through App Installer (Deck >= 1.6.38), the same file as nbte/c/nbte_notify.h.

    nbte notify APP "text"            show the pop-up in the running emulator (through nbte.emu.guest)
    nbte notify APP "text" --print    print the shell line that does it, to run on a car over SSH

On the head unit: write(app, text), read(app). The file is /dev/shmem/nbte/notify/<App>.txt, "<seq>\\n<text>\\n";
Deck opens its pop-up once per new seq, with the text and a button that opens the app. The text is one printable
ASCII line of at most 60 characters: the pop-up shows char strings as Latin-1 only.
"""

import argparse
import re
import sys
from pathlib import Path

DIRECTORY = Path("/dev/shmem/nbte/notify")
TEXT_MAX = 60


def _path(app):
    if not re.fullmatch(r"[A-Za-z0-9_-]+", app):
        raise ValueError("Invalid app folder")
    return DIRECTORY / (app + ".txt")


def _check_text(text):
    text = text[:TEXT_MAX]
    if not text or not re.fullmatch("[ -~]*", text):
        raise ValueError("Expected one printable ASCII line")
    return text


def parse(text):
    """Return (seq, text) of a notification file; (0, "") when it is not valid."""
    first, _, rest = text[:96].partition("\n")
    if not re.fullmatch("[0-9]{1,9}", first):
        return 0, ""
    line = rest.partition("\n")[0][:TEXT_MAX]
    if not line or not re.fullmatch("[ -~]*", line):
        return 0, ""
    return int(first), line


def read(app):
    """The app's last notification, (0, "") when there is none."""
    try:
        with _path(app).open("rb") as stream:
            return parse(stream.read(96).decode("ascii", "replace"))
    except OSError:
        return 0, ""


def write(app, text):
    """Publish a notification atomically; returns its seq."""
    path = _path(app)
    text = _check_text(text)
    seq, _ = read(app)
    seq = 1 if seq >= 999999999 else seq + 1
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".txt.tmp")
    try:
        tmp.write_bytes(("%d\n%s\n" % (seq, text)).encode("ascii"))
        tmp.replace(path)
    finally:
        tmp.unlink(missing_ok=True)
    return seq


def shell_line(app, text):
    """A line for the head unit's ksh that raises seq and writes the file. /dev/shmem takes no mkdir (a file with a
    slash in its name makes the folder), no rename over a file, and the unit has no printf or head: the file is
    written in place with echo, so no backslash. A reader that catches it half written sees no notification yet."""
    path = _path(app)
    text = _check_text(text)
    if "\\" in text:
        raise ValueError("No backslash in a shell notification")
    text = text.replace("'", "'\\''")
    return ("s=0; [ -f %s ] && read s < %s; case \"$s\" in ''|*[!0-9]*) s=0;; esac; "
            "{ echo $((s + 1)); echo '%s'; } > %s" % (path, path, text, path))


def main(argv=None):
    """The `nbte notify` command."""
    parser = argparse.ArgumentParser(prog="nbte notify", description="Show a pop-up notification for an app.")
    parser.add_argument("app", help="the app's folder name, e.g. Weather (its button opens that app)")
    parser.add_argument("text", help="one ASCII line, at most %d characters" % TEXT_MAX)
    parser.add_argument("--print", action="store_true", help="print the shell line instead of running it")
    args = parser.parse_args(argv)
    try:
        line = shell_line(args.app, args.text)
    except ValueError as error:
        parser.error(str(error))
    if args.print:
        print(line)
        return 0
    from nbte.emu import guest
    result = guest.ssh(line)
    if result.returncode:
        print("nbte notify: the emulator guest did not take it (exit %d)" % result.returncode, file=sys.stderr)
    return result.returncode


if __name__ == "__main__":
    sys.exit(main())
