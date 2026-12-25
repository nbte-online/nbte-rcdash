"""The `nbte` command: one entry point for the tools of the SDK.

    nbte <tool> [arguments...]
    nbte version

Package tools are modules of this package with their own main(argv). Workspace commands (dev, test, deploy, emu,
drive) run the scripts of the developer's workspace, found by nbte.workspace, so they work from any directory inside
it. `nbte <tool> --help` prints that tool's usage.
"""
import importlib
import os
import subprocess
import sys
from importlib import metadata

from nbte import workspace

TOOLS = {
    "nav": ("nbte.nav", "manoeuvre arrow and distance on the cluster and HUD"),
    "lint": ("nbte.lint", "check code against the coding standard (new problems only, see lint-baseline.txt)"),
    "labels": ("nbte.labels", "check an app's XML: clipped texts, unreachable rows, repeated ids"),
    "statepreview": ("nbte.statepreview", "preview and check HMI screens from app XML"),
    "gallery": ("nbte.gallery", "sheet of an app's own drawn screens in every state, drawn on this computer"),
    "iap2": ("nbte.iap2", "decode CarPlay route guidance records"),
    "symbols": ("nbte.check_symbols", "check that a plugin's imports exist in the firmware libraries"),
    "notify": ("nbte.notify", "pop-up notification for an app through App Installer (emulator, or --print for a car)"),
    "theme": ("nbte.theme", "HMI colour themes: list and patch the colour registry"),
    "web": ("nbte.web.tool", "web apps: new, check, serve on this computer, pack"),
    "guest": ("nbte.emu.guest", "emulator: run a command or copy a file in the guest"),
    "frames": ("nbte.emu.frames", "emulator: save the current frame of a display as PNG"),
    "font6wb": ("nbte.emu.font6wb", "emulator: check the 6WB text font against nbte.nav (check, scan)"),
    "menu": ("nbte.emu.menu", "emulator: walk a menu path and save the screen it ends on"),
    "runs": ("nbte.emu.runs", "emulator: where the live run is"),
}

# name -> (script inside the workspace, arguments put before the user's, description)
WORKSPACE_COMMANDS = {
    "dev": ("tools/dev.py", [], "emulator: check, build, hot deploy, review and test one app"),
    "test": ("tools/test.py", [], "run the host test suites of the workspace"),
    "deploy": ("devtools/nbtdev/nbt_dev.py", ["deploy"], "build and install an app (emulator, or a car with --host)"),
    "emu": ("tools/emu.py", [], "emulator: up, down, restart, status"),
    "drive": ("tools/hmi_drive.py", [], "emulator: controller keys and a screenshot"),
}


def usage():
    """The help text: every tool and workspace command with its one-line description."""
    names = [*TOOLS, *WORKSPACE_COMMANDS, "version"]
    width = max(len(name) for name in names)
    lines = ["usage: nbte <tool> [arguments...]", "", "tools:"]
    lines += ["  %-*s  %s" % (width, name, about) for name, (_, about) in TOOLS.items()]
    lines += ["", "workspace commands (run inside your apps workspace, or set NBTE_WORKSPACE):"]
    lines += ["  %-*s  %s" % (width, name, about) for name, (_, _, about) in WORKSPACE_COMMANDS.items()]
    lines += ["", "  %-*s  %s" % (width, "version", "version of the SDK")]
    return "\n".join(lines)


def version():
    """Version of the installed nbte-sdk package."""
    try:
        return metadata.version("nbte-sdk")
    except metadata.PackageNotFoundError:
        return "not installed (running from the source tree)"


def sdk_dir():
    """The directory that holds this package, so workspace scripts import the same nbte."""
    return os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def run_workspace_command(name, arguments):
    """Runs a script of the workspace with the same Python and this SDK on its path; returns its exit status."""
    script, prefix, _ = WORKSPACE_COMMANDS[name]
    root = workspace.root()
    path = os.path.join(root, script)
    if not os.path.exists(path):
        print("nbte %s: no %s in the workspace %s\n(run inside your apps workspace or set NBTE_WORKSPACE)"
              % (name, script, root), file=sys.stderr)
        return 2
    env = dict(os.environ, NBTE_WORKSPACE=root)
    env["PYTHONPATH"] = os.pathsep.join(filter(None, [sdk_dir(), env.get("PYTHONPATH")]))
    return subprocess.run([sys.executable, path, *prefix, *arguments], cwd=root, env=env).returncode


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    if not args or args[0] in ("-h", "--help"):
        print(usage())
        return 0
    if args[0] == "version":
        print(version())
        return 0
    if args[0] in WORKSPACE_COMMANDS:
        return run_workspace_command(args[0], args[1:])
    if args[0] not in TOOLS:
        print("nbte: no tool named %r\n\n%s" % (args[0], usage()), file=sys.stderr)
        return 2
    return importlib.import_module(TOOLS[args[0]][0]).main(args[1:])


if __name__ == "__main__":
    sys.exit(main())
