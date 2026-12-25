"""nbte web: make, check, try and pack a web app for the head unit (guide: docs/web-apps.md).

  nbte web new Tachometer            a folder with a working app: page, script, style, nbtapp.ini, version.txt
  nbte web check Tachometer          what the engine or the head unit cannot take
  nbte web serve Tachometer          the app in this computer's browser with made-up car data
  nbte web pack Tachometer --out .   Tachometer.nbtpkg, the archive for a release or the installer
  nbte web bundle --out nbteweb.pyz  this tool as one file that needs only Python: python3 nbteweb.pyz new ...
"""
import argparse
import os
import pkgutil
import sys
import zipfile

from nbte.web import check, serve

TEMPLATE = ("index.html", "app.js", "style.css", "nbtapp.ini", "version.txt")
BUNDLE = ("__init__.py", "check.py", "serve.py", "tool.py", "nbte.js")
PACKED_DATE = (2020, 1, 1, 0, 0, 0)    # the same files give the same archive


def read_own(name):
    """A data file of this tool; it may lie inside the one-file bundle, so it is read as package data."""
    return pkgutil.get_data("nbte.web", name)


def new(folder):
    """Writes the template into the new FOLDER; the folder's name becomes the app's name."""
    name = check.app_name(folder)
    if not check.NAME.match(name):
        raise SystemExit("%r cannot be an app name: letters, digits, _ and - only" % name)
    if os.path.exists(folder):
        raise SystemExit("%s is there already" % folder)
    os.makedirs(folder)
    for file in TEMPLATE:
        with open(os.path.join(folder, file), "wb") as f:
            f.write(read_own("template/" + file).replace(b"@NAME@", name.encode()))
    print("%s: try it with  nbte web serve %s" % (name, folder))


def require_good(folder):
    """Ends the program with the list of problems when the app has any."""
    problems = check.check_folder(folder)
    if problems:
        raise SystemExit("\n".join(problems))


def print_hints(folder):
    """What may not work, to the error stream: it does not stop the packing."""
    if os.path.isdir(folder):
        for hint in check.hints_folder(folder):
            print("hint: " + hint, file=sys.stderr)


def pack(folder, out):
    """<out>/<App>.nbtpkg with <App>/<file> inside; returns its path."""
    require_good(folder)
    name = check.app_name(folder)
    os.makedirs(out, exist_ok=True)
    path = os.path.join(out, name + ".nbtpkg")
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as archive:
        for file in check.package_files(folder):
            with open(os.path.join(folder, file), "rb") as f:
                archive.writestr(zipfile.ZipInfo("%s/%s" % (name, file), PACKED_DATE), f.read(), zipfile.ZIP_DEFLATED)
    return path


def bundle(out):
    """This tool and its data as one runnable file OUT."""
    main = "from nbte.web.tool import main\nraise SystemExit(main())\n"
    with open(out, "wb") as f:
        f.write(b"#!/usr/bin/env python3\n")
        with zipfile.ZipFile(f, "w", zipfile.ZIP_DEFLATED) as archive:
            archive.writestr("__main__.py", main)
            archive.writestr("nbte/__init__.py", '"""Only nbte.web of the nbte SDK."""\n')
            for file in BUNDLE + tuple("template/" + name for name in TEMPLATE):
                archive.writestr("nbte/web/" + file, read_own(file))
    os.chmod(out, 0o755)


def run_server(folder, port):
    """Serves FOLDER until Ctrl+C."""
    for problem in check.check_folder(folder):
        print("warning: " + problem, file=sys.stderr)
    print_hints(folder)
    server = serve.make_server(folder, port)
    print("http://127.0.0.1:%d/%s/   Ctrl+C ends" % (server.server_address[1], check.app_name(folder)), flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


def parse_arguments(argv):
    """The command line as a namespace."""
    parser = argparse.ArgumentParser(prog="nbte web", description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    for name, about in (("new", "make an app from the template"), ("check", "find what would not work"),
                        ("serve", "try the app on this computer"), ("pack", "make the .nbtpkg archive")):
        command = commands.add_parser(name, help=about)
        command.add_argument("folder", help="the app's folder; its name is the app's name")
        if name == "serve":
            command.add_argument("--port", type=int, default=serve.PORT)
        if name == "pack":
            command.add_argument("--out", default=".", help="folder for the archive")
    commands.add_parser("bundle", help="this tool as one file").add_argument("--out", default="nbteweb.pyz")
    return parser.parse_args(argv)


def main(argv=None):
    """The command; 0 when all is well, 1 when `check` found something."""
    args = parse_arguments(argv)
    if args.command == "new":
        new(args.folder)
    elif args.command == "check":
        problems = check.check_folder(args.folder)
        print_hints(args.folder)
        print("\n".join(problems) or "%s: fine" % check.app_name(args.folder))
        return 1 if problems else 0
    elif args.command == "serve":
        run_server(args.folder, args.port)
    elif args.command == "pack":
        print(pack(args.folder, args.out))
    else:
        bundle(args.out)
        print(args.out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
