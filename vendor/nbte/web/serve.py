"""The head unit's web server for web apps, on this computer: the same addresses, the car's data made up.

  nbte web serve Tachometer        then open http://127.0.0.1:8420/Tachometer/ in a browser

GET /<App>/<file> and /nbte/nbte.js give the files, GET /nbte/car a drive that repeats every 40 seconds, and what the
app asks for with POST /nbte/notify/<App> and /nbte/list/<App> is printed. The rules are those of the real server
(apps/browser/src/br_web.h): only this computer, the header X-NBTE for data and actions.
"""
import http.server
import json
import os
import pkgutil
import time

from nbte.web import check

PORT = 8420
MOST_BODY = 1024
LOOP_SECONDS = 40.0
GEAR_TOPS = (35, 60, 90, 125)          # km/h where the next gear comes


def drive(seconds):
    """The made-up car at SECONDS: standing, up through four gears, back to a stop. CDS property -> its JSON text."""
    at = seconds % LOOP_SECONDS
    if at < 4:
        speed = 0.0
    elif at < 26:
        speed = 125.0 * (at - 4) / 22
    else:
        speed = max(0.0, 125.0 * (38 - at) / 12)
    gear = next((i for i, top in enumerate(GEAR_TOPS) if speed <= top), len(GEAR_TOPS) - 1)
    rpm = 800 if not speed else max(1000, int(6200 * speed / GEAR_TOPS[gear]))
    values = {"engine.RPMSpeed": {"RPMSpeed": rpm}, "driving.speedActual": {"speedActual": int(speed)},
              "driving.gear": {"gear": gear + 5 if speed else 3},
              "sensors.fuel": {"fuel": {"range": 542, "reserve": 0, "tanklevel": 46}}}
    return {name: json.dumps(value) for name, value in values.items()}


def answer_car(seconds):
    """The body of GET /nbte/car."""
    return json.dumps({"cds": drive(seconds), "gps": {"lat": 50.45, "lon": 30.52}, "mode": "comfort"})


class Handler(http.server.BaseHTTPRequestHandler):
    """One request; `folder` (the app's folder) and `port` are set by make_server."""
    folder = ""
    port = PORT
    server_version = "nbte-web"

    def log_message(self, *args):
        """Quiet: the page asks four times a second."""

    def reply(self, status, body=b"", kind="text/plain; charset=utf-8", place=""):
        """Sends one whole answer."""
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-cache")
        if place:
            self.send_header("Location", place)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def allowed(self):
        """The Host of this server only, as on the head unit."""
        if self.headers.get("Host") in ("127.0.0.1:%d" % self.port, "localhost:%d" % self.port):
            return True
        self.reply(403)
        return False

    def send_file(self, path):
        """A file of the app or of the SDK, 404 for the types the head unit does not serve."""
        kind = check.TYPES.get(os.path.splitext(path)[1])
        if not kind or not os.path.isfile(path):
            self.reply(404, b"404 Not Found")
            return
        with open(path, "rb") as f:
            self.reply(200, f.read(), kind)

    def do_GET(self):
        """Files and the car's data."""
        if not self.allowed():
            return
        path, app = self.path.partition("?")[0], check.app_name(self.folder)
        if path == "/nbte/car":
            if self.headers.get("X-NBTE") == "1":
                self.reply(200, answer_car(time.time()).encode(), check.TYPES[".json"])
            else:
                self.reply(403)
        elif path == "/nbte/nbte.js":
            self.reply(200, pkgutil.get_data("nbte.web", "nbte.js"), check.TYPES[".js"])
        elif path in ("/", "/" + app):
            self.reply(302, place="/%s/" % app)
        elif path.startswith("/%s/" % app) and path.count("/") == 2:
            name = path.rsplit("/", 1)[1] or check.read_ini(self.folder).get("web", "index.html")
            self.send_file(os.path.join(self.folder, name) if check.FILE_NAME.match(name) else "")
        else:
            self.reply(404, b"404 Not Found")

    do_HEAD = do_GET

    def do_POST(self):
        """Prints what the app asks the head unit for."""
        if not self.allowed():
            return
        length = self.headers.get("Content-Length", "0")
        if not length.isdigit() or int(length) > MOST_BODY:
            self.reply(400)
            return
        body = self.rfile.read(int(length)).decode("utf-8", "replace")
        action = self.path.split("/")[2] if self.path.count("/") == 3 and self.path.startswith("/nbte/") else ""
        if self.headers.get("X-NBTE") != "1" or action not in ("notify", "list"):
            self.reply(403 if action else 404)
            return
        print("%s: %s" % ({"notify": "pop-up", "list": "cluster"}[action], body.replace("\n", " | ") or "(off)"),
              flush=True)
        self.reply(200, b'{"ok":true}', check.TYPES[".json"])


def make_server(folder, port=PORT):
    """The server, not running yet; port 0 takes a free one."""
    handler = type("AppHandler", (Handler,), {"folder": os.path.abspath(folder)})
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), handler)
    handler.port = server.server_address[1]
    return server
