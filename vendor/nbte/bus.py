"""nbte.bus - the one contract our modules use to talk to each other on the head unit.

Two patterns, one wire frame. The frame is a 4-byte big-endian length followed by that many bytes
of UTF-8 JSON (<= MAX_FRAME). Requests are {"m": method, "a": args}; replies are {"ok": true,
"r": result} or {"ok": false, "e": message}.

  call pattern (request/response, the "gRPC analog"): a client opens a short-lived TCP connection to
      127.0.0.1:<port>, sends one request frame, reads one reply frame. serve() runs the other end.
      Use it for commands between two running processes ("launch app X", "send this nav frame").

  state pattern (publish/subscribe of the latest value): a producer atomically overwrites a small
      file with one request-shaped frame payload; consumers read whatever is there now. This mirrors
      what NetLink/RCDash/Weather already do with screen.txt, and is the only safe shape on QNX 6.5,
      whose /dev/shmem has no rename() (see apps/netlink write_atomic). Use it for the latest status.

  capabilities: provide(cap, args) / use(cap) put the state pattern under the names from nbtapp.ini, so
      "requires=internet" in a manifest and use("internet") in code mean the same thing (see below).

Framing is pure (encode_frame / decode_frame / pack / unpack) and has no I/O, so it is testable without
sockets. The C/C++ side of the same contract is apps/sdk/nbte_bus.hpp. stdlib only, Python 3.9+.
"""

import json
import os
import socket
import struct
import threading

DEFAULT_HOST = "127.0.0.1"
MAX_FRAME = 1 << 20          # 1 MiB: a bus message is small; anything larger is a bug or an attack
_LEN = struct.Struct(">I")


class BusError(Exception):
    """A call reached the server but the method raised, or the peer returned {"ok": false}."""


# ---- frame = 4-byte big-endian length + JSON (pure, no I/O) ------------------------------------------------------

def encode_frame(obj):
    """Serialize a JSON-able object to one length-prefixed frame (bytes)."""
    body = json.dumps(obj, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    if len(body) > MAX_FRAME:
        raise BusError(f"frame too large: {len(body)} > {MAX_FRAME}")
    return _LEN.pack(len(body)) + body


def decode_frame(buf):
    """Parse one complete frame from the front of buf; return (obj, rest). Raise if buf holds less
    than a whole frame, so a reader can keep appending until this stops raising."""
    if len(buf) < _LEN.size:
        raise BusError("short frame: no length yet")
    (n,) = _LEN.unpack(buf[:_LEN.size])
    if n > MAX_FRAME:
        raise BusError(f"frame length out of range: {n}")
    end = _LEN.size + n
    if len(buf) < end:
        raise BusError("short frame: body incomplete")
    return json.loads(buf[_LEN.size:end].decode("utf-8")), buf[end:]


def pack_request(method, args=None):
    return encode_frame({"m": method, "a": {} if args is None else args})


def pack_reply(ok, payload):
    return encode_frame({"ok": True, "r": payload} if ok else {"ok": False, "e": str(payload)})


# ---- socket helpers: read exactly one frame off a connection ----------------------------------------------------

def _recv_frame(conn):
    buf = b""
    while True:
        try:
            return decode_frame(buf)[0]
        except BusError as e:
            if not str(e).startswith("short frame"):
                raise
        chunk = conn.recv(65536)
        if not chunk:
            raise BusError("connection closed before a full frame arrived")
        buf += chunk
        if len(buf) > MAX_FRAME + _LEN.size:
            raise BusError("peer sent more than one frame or an oversize frame")


# ---- call pattern: request/response over a short-lived TCP connection -------------------------------------------

def call(port, method, args=None, host=DEFAULT_HOST, timeout=5.0):
    """Send one request to a serve() endpoint and return its result. Raise BusError on {"ok": false}."""
    with socket.create_connection((host, port), timeout=timeout) as conn:
        conn.settimeout(timeout)
        conn.sendall(pack_request(method, args))
        conn.shutdown(socket.SHUT_WR)
        reply = _recv_frame(conn)
    if not reply.get("ok"):
        raise BusError(reply.get("e", "remote error"))
    return reply.get("r")


class Server:
    """A threaded TCP endpoint. handlers maps a method name to a callable taking the args object and
    returning a JSON-able result; raising inside a handler becomes an {"ok": false} reply, never a crash."""

    def __init__(self, handlers, host=DEFAULT_HOST, port=0):
        self.handlers = dict(handlers)
        self._sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._sock.bind((host, port))
        self._sock.listen(16)
        self.host, self.port = self._sock.getsockname()
        self._thread = None
        self._stop = False

    def _serve_one(self, conn):
        with conn:
            conn.settimeout(5.0)
            try:
                req = _recv_frame(conn)
                method = req.get("m")
                handler = self.handlers.get(method)
                if handler is None:
                    conn.sendall(pack_reply(False, f"unknown method: {method!r}"))
                    return
                conn.sendall(pack_reply(True, handler(req.get("a") or {})))
            except BusError as e:
                try:
                    conn.sendall(pack_reply(False, str(e)))
                except OSError:
                    pass
            except Exception as e:                       # a handler bug must not take the server down
                try:
                    conn.sendall(pack_reply(False, f"{type(e).__name__}: {e}"))
                except OSError:
                    pass

    def _loop(self):
        while not self._stop:
            try:
                conn, _ = self._sock.accept()
            except OSError:
                break
            threading.Thread(target=self._serve_one, args=(conn,), daemon=True).start()

    def start(self):
        self._thread = threading.Thread(target=self._loop, daemon=True)
        self._thread.start()
        return self

    def close(self):
        """Stops accepting calls and waits up to 2 s for the accept thread."""
        self._stop = True
        try:
            self._sock.close()
        except OSError:
            pass
        if self._thread:
            self._thread.join(timeout=2.0)

    def __enter__(self):
        return self.start()

    def __exit__(self, *exc):
        self.close()


def serve(handlers, host=DEFAULT_HOST, port=0):
    """Convenience: build and start a Server."""
    return Server(handlers, host=host, port=port).start()


# ---- state pattern: atomically publish the latest value to a file; read it back ---------------------------------

def publish_state(path, method, args=None):
    """Overwrite path in place with one request-shaped frame. No rename (QNX 6.5 /dev/shmem has none):
    a single write() plus a truncate of any old tail, so a concurrent reader never sees a torn length."""
    frame = pack_request(method, args)
    fd = os.open(path, os.O_WRONLY | os.O_CREAT, 0o644)
    try:
        n = os.write(fd, frame)
        os.ftruncate(fd, n)
        try:
            os.fsync(fd)
        except OSError:
            pass
    finally:
        os.close(fd)
    return len(frame)


def read_state(path):
    """Return (method, args) from a published state file, or None if it is absent or not yet a full frame."""
    try:
        with open(path, "rb") as f:
            buf = f.read(MAX_FRAME + _LEN.size)
    except FileNotFoundError:
        return None
    try:
        obj, _ = decode_frame(buf)
    except BusError:
        return None
    return obj.get("m"), (obj.get("a") or {})


# ---- capabilities: the runtime side of nbtapp.ini provides= / requires= / optional= ------------------------------
#
# A capability name from nbtapp.ini is also its nbus address: the provider publishes state file <CAPS_DIR>/<cap>
# (method = cap) and refreshes it every cycle with "ts" (epoch seconds). A consumer calls use(cap): it gets the
# args dict, or None when no provider is installed, it has not published yet, or its last value is older than
# max_age (provider died). None means "degrade": run without it, or fall back to doing the job yourself.

CAPS_DIR = "/dev/shmem/nbte"     # RAM on the head unit; NBTE_CAPS overrides it (host tests, emulator)
DEFAULT_MAX_AGE = 120            # seconds; providers refresh far more often than this


def caps_dir():
    return os.environ.get("NBTE_CAPS") or CAPS_DIR


def provide(cap, args, now=None):
    """Publish the latest value of capability cap; adds "ts". Returns the path written."""
    import time
    d = caps_dir()
    os.makedirs(d, exist_ok=True)
    path = os.path.join(d, cap)
    publish_state(path, cap, dict(args or {}, ts=int(time.time() if now is None else now)))
    return path


def use(cap, max_age=DEFAULT_MAX_AGE, now=None):
    """Latest value of capability cap as a dict, or None if absent, malformed or stale."""
    import time
    st = read_state(os.path.join(caps_dir(), cap))
    if not st or st[0] != cap:
        return None
    args = st[1]
    ts = args.get("ts")
    t = time.time() if now is None else now
    if not isinstance(ts, (int, float)) or abs(t - ts) > max_age:
        return None
    return args


# ---- tiny CLI for manual testing against a live endpoint --------------------------------------------------------

def _main(argv):
    import argparse
    p = argparse.ArgumentParser(prog="nbte.bus", description="nbus: call a serve() endpoint or echo-serve for testing.")
    sub = p.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("call", help="send one request and print the JSON result")
    c.add_argument("port", type=int)
    c.add_argument("method")
    c.add_argument("args", nargs="?", default="{}", help='JSON object, e.g. \'{"x":1}\'')
    c.add_argument("--host", default=DEFAULT_HOST)
    s = sub.add_parser("echo-serve", help="serve ping/echo on a port until Ctrl-C (for manual testing)")
    s.add_argument("port", type=int)
    s.add_argument("--host", default=DEFAULT_HOST)
    u = sub.add_parser("use", help="print the current value of a capability (state file in $NBTE_CAPS)")
    u.add_argument("cap")
    a = p.parse_args(argv)
    if a.cmd == "use":
        v = use(a.cap)
        print(json.dumps(v, ensure_ascii=False) if v is not None else f"{a.cap}: no live provider")
        return 0 if v is not None else 1
    if a.cmd == "call":
        print(json.dumps(call(a.port, a.method, json.loads(a.args), host=a.host), ensure_ascii=False))
        return 0
    srv = serve({"ping": lambda _: "pong", "echo": lambda args: args}, host=a.host, port=a.port)
    print(f"nbus echo endpoint on {srv.host}:{srv.port} (ping, echo); Ctrl-C to stop")
    try:
        threading.Event().wait()
    except KeyboardInterrupt:
        srv.close()
    return 0


if __name__ == "__main__":
    import sys
    sys.exit(_main(sys.argv[1:]))
