"""QMP: one command to a running QEMU through its monitor socket (emulator only).

The head unit's run and the 6WB cluster's run each have a qmp.sock (see nbte.emu.runs). A QMP session starts with a
greeting, needs qmp_capabilities, and may interleave events with replies; this module hides all of that.

    qmp.command(sock, "screendump", filename="/abs/out.png", format="png")
    qmp.hmp(sock, "gdbserver tcp:127.0.0.1:12346")     # a human monitor command line, returns its text
"""
import json
import socket


class QmpError(RuntimeError):
    """QEMU answered with an error reply; the message is QEMU's own description."""


def _exchange(stream, message):
    stream.write(json.dumps(message) + "\n")
    stream.flush()
    while True:                                       # skip asynchronous events until the reply comes
        reply = json.loads(stream.readline())
        if "error" in reply:
            raise QmpError("QMP %s: %s" % (message["execute"], reply["error"].get("desc", reply["error"])))
        if "return" in reply:
            return reply["return"]


def command(qmp_socket, name, timeout=20, **arguments):
    """Runs one QMP command and returns its "return" value; raises QmpError on an error reply."""
    with socket.socket(socket.AF_UNIX) as link:
        link.settimeout(timeout)
        link.connect(str(qmp_socket))
        stream = link.makefile("rw")
        stream.readline()                             # greeting
        _exchange(stream, {"execute": "qmp_capabilities"})
        message = {"execute": name}
        if arguments:
            message["arguments"] = arguments
        return _exchange(stream, message)


def hmp(qmp_socket, command_line, timeout=20):
    """Runs one human monitor command line and returns the text it printed."""
    return command(qmp_socket, "human-monitor-command", timeout=timeout, **{"command-line": command_line})
