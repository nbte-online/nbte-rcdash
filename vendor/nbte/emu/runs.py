"""Find the live emulator run dirs and the URLs of its host services.

    python3 -m nbte.emu.runs           print the newest head unit run, 6WB run and kombi-sim URL
"""
import os
from pathlib import Path

RUNS = Path(os.environ.get("IDRIVE_RUNS", Path.home() / ".cache/idrive6/runs"))
BIMMULATOR = Path(os.environ.get("NBTE_BIMMULATOR", Path.home() / "nbtevo_emu/bimmulator"))
WEB_URL = os.environ.get("NBTE_IDRIVE_WEB", "http://127.0.0.1:8780")
SERIAL_SOCKET = Path(os.environ.get("IDRIVE_SERIAL0_SOCKET", "/tmp/idrive6-serial0.sock"))


def _newest(predicate, root=None):
    root = Path(root or RUNS)
    dirs = [p for p in root.glob("*") if p.is_dir() and predicate(p)] if root.exists() else []
    return max(dirs, key=lambda p: p.stat().st_mtime, default=None)


def head_unit_run(root=None):
    """Newest head unit run dir (has an ANGLE server log), or None."""
    return _newest(lambda p: not p.name.startswith("6wb-") and (p / "angle-server.log").exists(), root)


def sixwb_run(root=None):
    """Newest live 6WB run dir (has a QMP socket), or None."""
    return _newest(lambda p: p.name.startswith("6wb-") and (p / "qmp.sock").exists(), root)


def require(run, what):
    if run is None:
        raise SystemExit(f"no running {what} under {RUNS}")
    return run


def kombi_url(root=None):
    """kombi-sim base URL the launcher wrote into the 6WB run dir, or None."""
    run = sixwb_run(root)
    try:
        return (run / "kombi-url").read_text().strip() or None if run else None
    except OSError:
        return None


def vehicle_ram(root=None):
    return require(sixwb_run(root), "6WB") / "vehicle.ram"


def main(argv=None):
    print(f"head unit  {head_unit_run()}")
    print(f"6WB        {sixwb_run()}")
    print(f"kombi-sim  {kombi_url()}")
    print(f"idrive-web {WEB_URL}")


if __name__ == "__main__":
    main()
