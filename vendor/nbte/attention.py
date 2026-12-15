"""Actions waiting for the driver. Use write("Weather", 1, "Choose a city"), read("Weather"), clear("Weather")."""

import re
from pathlib import Path

DIRECTORY = Path("/var/opt/nbte/attention")


def _path(app):
    if not re.fullmatch(r"[A-Za-z0-9_-]+", app):
        raise ValueError("Invalid app folder")
    return DIRECTORY / (app + ".txt")


def parse(text):
    """Return a bounded count and a single printable English line."""
    first, _, rest = text[:128].partition("\n")
    if len(first) == 128 or not re.fullmatch("[0-9]+", first):
        return 0, ""
    count = min(int(first), 99)
    reason = rest.partition("\n")[0][:40]
    return count, reason if count and re.fullmatch("[ -~]*", reason) else ""


def read(app):
    """Read an app's current actions, defaulting to none."""
    try:
        with _path(app).open("rb") as stream:
            return parse(stream.read(128).decode("ascii", "replace"))
    except OSError:
        return 0, ""


def write(app, count, reason=""):
    """Atomically publish the app's actions. Only one writer per folder."""
    path = _path(app)
    count = max(0, min(99, int(count)))
    reason = reason[:40] if count and reason else ""
    if not re.fullmatch("[ -~]*", reason):
        raise ValueError("Expected one printable ASCII line")
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".txt.tmp")
    try:
        tmp.write_bytes((str(count) + "\n" + (reason + "\n" if reason else "")).encode("ascii"))
        tmp.replace(path)
    finally:
        tmp.unlink(missing_ok=True)


def clear(app):
    write(app, 0)
