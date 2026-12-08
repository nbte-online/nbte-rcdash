"""Read-only debugging of the live 6WB (MIPS, QEMU gdbstub started over its QMP socket).

    python3 -m nbte.emu.gdb break TIMEOUT ADDR [ADDR...]   stop at the first hit, print registers, resume
    python3 -m nbte.emu.gdb trace SECONDS ADDR [ADDR...]   log every hit for SECONDS (single-steps past each)

Allowed: breakpoints, register and memory reads, single steps, detach. Never register writes or call injection
(the guest state must stay the firmware's own). BREAK_STACK=N with `break` also dumps N stack bytes.
"""
import os
import socket
import sys
import time

from nbte.emu import qmp, runs

PORT = 12347
FORBIDDEN = {0x804BD1F4}        # trace flag setter: hitting it changes the firmware's behaviour
MAX_TRACE_HITS = 2000
REGISTER_NAMES = {2: "v0", 3: "v1", 4: "a0", 5: "a1", 6: "a2", 7: "a3", 16: "s0", 17: "s1", 18: "s2",
                  29: "sp", 31: "ra", 37: "pc"}


def packet(body):
    """GDB remote serial protocol framing: $body#checksum."""
    data = body.encode()
    return b"$" + data + b"#%02x" % (sum(data) & 0xFF)


class Remote:
    """Minimal GDB remote client (acknowledged mode)."""

    def __init__(self, port, timeout=10):
        self.timeout = timeout
        self.socket = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.buffer = b""

    def close(self):
        self.socket.close()

    def _fill(self):
        chunk = self.socket.recv(4096)
        if not chunk:
            raise ConnectionError("gdbstub closed the connection")
        self.buffer += chunk

    def read_packet(self):
        """Waits for the next $...#xx packet, acknowledges it and returns its body."""
        while True:
            start = self.buffer.find(b"$")
            end = self.buffer.find(b"#", start + 1) if start >= 0 else -1
            if end >= 0 and len(self.buffer) >= end + 3:
                body = self.buffer[start + 1:end]
                self.buffer = self.buffer[end + 3:]
                self.socket.sendall(b"+")
                return body.decode()
            self._fill()

    def _wait_ack(self):
        while True:
            if not self.buffer:
                self._fill()
            first, self.buffer = self.buffer[:1], self.buffer[1:]
            if first == b"+":
                return

    def command(self, body):
        self.socket.sendall(packet(body))
        self._wait_ack()
        return self.read_packet()

    def resume_until_stop(self, timeout):
        """Continue; returns the stop reply, or None after interrupting when nothing stopped within timeout."""
        self.socket.sendall(packet("c"))
        self._wait_ack()
        self.socket.settimeout(max(0.05, timeout))
        try:
            return self.read_packet()
        except socket.timeout:
            self.socket.settimeout(self.timeout)
            self.socket.sendall(b"\x03")
            self.read_packet()
            return None
        finally:
            self.socket.settimeout(self.timeout)


def guest_address(address):
    """Sign-extended 64-bit address of a KSEG0 firmware address."""
    if address & 0xFFFFFFFF in FORBIDDEN:
        raise ValueError(f"{address:#x} must never be traced or broken on")
    return 0xFFFFFFFF00000000 | (address & 0xFFFFFFFF)


def parse_registers(reply):
    """g packet -> list of 32-bit register values (MIPS64 sends 64-bit little-endian slots)."""
    return [int.from_bytes(bytes.fromhex(reply[i:i + 16]), "little") & 0xFFFFFFFF for i in range(0, len(reply), 16)]


def format_registers(registers):
    return " ".join(f"{name}={registers[i]:08x}" for i, name in REGISTER_NAMES.items() if i < len(registers))


class Session:
    """Attach to the live 6WB, with breakpoints removed and the guest resumed on exit."""

    def __init__(self, addresses, run=None, port=PORT):
        self.addresses = [guest_address(a) for a in addresses]
        self.run = run or runs.require(runs.sixwb_run(), "6WB")
        self.port = port
        self.remote = None

    def __enter__(self):
        qmp.hmp(self.run / "qmp.sock", f"gdbserver tcp:127.0.0.1:{self.port}")
        self.remote = Remote(self.port)
        self.remote.command("?")
        self.arm(True)
        return self

    def __exit__(self, *exc):
        try:
            self.arm(False)
            self.remote.command("D")
        finally:
            self.remote.close()

    def arm(self, on):
        """Sets or removes the breakpoints of this session."""
        for address in self.addresses:
            reply = self.remote.command(("Z0" if on else "z0") + f",{address:x},4")
            if on and reply != "OK":
                raise RuntimeError(f"cannot set a breakpoint at {address:#x}: {reply!r}")

    def registers(self):
        return parse_registers(self.remote.command("g"))

    def memory(self, address, length):
        return bytes.fromhex(self.remote.command(f"m{guest_address(address):x},{length:x}"))

    def step_past(self):
        self.arm(False)
        self.remote.command("s")
        self.arm(True)


def break_once(addresses, timeout, stack_bytes=0):
    """Registers at the first hit (or None), plus stack bytes when asked."""
    with Session(addresses) as session:
        hit = session.remote.resume_until_stop(timeout)
        registers = session.registers()
        stack = session.memory(registers[29], stack_bytes) if hit and stack_bytes else b""
    return (registers if hit else None), stack


def trace(addresses, seconds, emit=print):
    """Call emit(line) for every hit within seconds; returns the hit count."""
    hits = 0
    end = time.time() + seconds
    with Session(addresses) as session:
        while time.time() < end and hits < MAX_TRACE_HITS:
            if session.remote.resume_until_stop(end - time.time()) is None:
                break
            emit(f"{time.time():.3f} {format_registers(session.registers())}")
            hits += 1
            session.step_past()
    return hits


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    if len(args) < 3 or args[0] not in ("break", "trace"):
        raise SystemExit(__doc__)
    seconds, addresses = float(args[1]), [int(a, 16) for a in args[2:]]
    if args[0] == "break":
        registers, stack = break_once(addresses, seconds, int(os.environ.get("BREAK_STACK", "0"), 0))
        if stack:
            print("stack", " ".join(f"{o:x}:{stack[o:o + 4].hex()}" for o in range(0, len(stack), 4)))
        print(f"HIT {format_registers(registers)}" if registers else "no hit")
    else:
        print("hits", trace(addresses, seconds, lambda line: print(line, flush=True)))


if __name__ == "__main__":
    main()
