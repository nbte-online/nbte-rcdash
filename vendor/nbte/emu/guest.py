"""Shell access to the emulated head unit: run commands and upload files over the guest's own sshd.

    python3 -m nbte.emu.guest enable                 start inetd in the guest (serial shell) + host port 2222
    python3 -m nbte.emu.guest run 'pidin ar'         run a command, exit with its status
    python3 -m nbte.emu.guest upload LOCAL REMOTE    copy a file and make it executable

Needs a profile with the serial shell socket (IDRIVE_SERIAL0_BACKEND=socket, IDRIVE_DEBUG_SHELL=1), e.g.
work/profiles/f32-id6-light-sipc.json. Uses the stock root password of the emulator image; for the car use the
installer, not this module. /dev/shmem has no rename, so uploads go through rm + cat (not .part + mv).
"""
import os
import socket
import subprocess
import sys
import tempfile
import time

from nbte.emu import qmp, runs

GUEST_ADDRESS = "160.48.199.225"
NETDEV = "idrive-net"
SSH_PORT = int(os.environ.get("NBTE_GUEST_SSH_PORT", "2222"))
ROOT_PASSWORD = "ts&SK412"
SSH_OPTIONS = ["-p", str(SSH_PORT), "-o", "HostKeyAlgorithms=+ssh-rsa", "-o", "PubkeyAcceptedAlgorithms=+ssh-rsa",
               "-o", "StrictHostKeyChecking=no", "-o", "UserKnownHostsFile=/dev/null", "-o", "LogLevel=ERROR",
               "-o", "ConnectTimeout=10",
               # one connection for every call: the guest's inetd starts an sshd per connection and stops answering
               # after a few hundred in a row (menu walks, reviews); a dead guest ends a session in 2 min, not never.
               # Not sooner: a guest busy for 15 s (a 25 MB upload, an HMI restart) took the shared connection and
               # every session in it down with exit 255
               "-o", "ControlMaster=auto", "-o", f"ControlPath={tempfile.gettempdir()}/nbte-emu-ssh-%p",
               "-o", "ControlPersist=300", "-o", "ServerAliveInterval=15", "-o", "ServerAliveCountMax=8",
               # the guest has the password only; keys offered by the host's ssh-agent first end in "Too many
               # authentication failures" once the agent holds five of them
               "-o", "PubkeyAuthentication=no"]


def _quote(text):
    return "'" + text.replace("'", "'\\''") + "'"


def ssh(command, stdin=None, capture=False, stdout=None):
    """Run command in the guest; returns the CompletedProcess. stdout: a binary file that gets the output."""
    with tempfile.TemporaryDirectory() as directory:
        askpass = os.path.join(directory, "askpass")
        with open(askpass, "w") as f:
            f.write(f"#!/bin/sh\necho {_quote(ROOT_PASSWORD)}\n")
        os.chmod(askpass, 0o700)
        env = dict(os.environ, SSH_ASKPASS=askpass, SSH_ASKPASS_REQUIRE="force",
                   DISPLAY=os.environ.get("DISPLAY", ":0"))
        if stdout is not None:
            return subprocess.run(["ssh", *SSH_OPTIONS, "root@127.0.0.1", command], stdin=stdin, env=env,
                                  stdout=stdout, stderr=subprocess.DEVNULL)
        return subprocess.run(["ssh", *SSH_OPTIONS, "root@127.0.0.1", command], stdin=stdin, env=env,
                              capture_output=capture, text=capture)


def upload(local, remote):
    """Copies a host file to the guest through ssh and makes it executable."""
    with open(local, "rb") as f:
        result = ssh(f"rm -f {_quote(remote)} && cat > {_quote(remote)} && chmod +x {_quote(remote)}", stdin=f)
    if result.returncode:
        raise RuntimeError(f"upload of {local} to {remote} failed ({result.returncode})")


# The guest's SPI drivers: without SPI hardware they spin and starve everything else, the network first of all
SPI_SPINNERS = ("dev-spi-omap543x", "devf-spi")


def free_console():
    """Ctrl-C on the serial console: a command cut in the middle leaves the shell waiting for a closing quote.

    Everything sent after that is swallowed as text, so the network can be neither started nor repaired."""
    with socket.socket(socket.AF_UNIX) as console:
        console.connect(str(runs.SERIAL_SOCKET))
        console.sendall(b"\x03\r\n")
        time.sleep(0.5)


def enable():
    """Start the guest's inetd on the isolated stack and forward host 127.0.0.1:SSH_PORT to its sshd."""
    shell = runs.BIMMULATOR / "tools/guest-shell.py"
    free_console()
    subprocess.run([sys.executable, str(shell), "--sock", str(runs.SERIAL_SOCKET),
                    # before the network: with both CPUs taken it loses its adapter while starting
                    "slay -9 -f %s >/dev/null 2>&1; true" % " ".join(SPI_SPINNERS),
                    # sshd needs /dev/random; "[i]netd" keeps grep from finding itself in the process list
                    "[ -e /dev/random ] || random -t & "
                    "pidin ar | grep -q '[i]netd' || SOCK=/idrive inetd & echo started"], check=True)
    run = runs.require(runs.head_unit_run(), "head unit")
    # QEMU refuses a second forward of the same host port, so ask first: enable() runs on every start step.
    forwards = qmp.hmp(run / "qmp.sock", "info usernet")
    if any(line.split()[3:4] == [str(SSH_PORT)] for line in forwards.splitlines() if "HOST_FORWARD" in line):
        print(f"guest sshd at 127.0.0.1:{SSH_PORT} (already forwarded)")
        return
    try:
        message = qmp.hmp(run / "qmp.sock", f"hostfwd_add {NETDEV} tcp:127.0.0.1:{SSH_PORT}-{GUEST_ADDRESS}:22")
    except qmp.QmpError as error:
        message = str(error)
    print(message.strip() or f"guest sshd at 127.0.0.1:{SSH_PORT}")


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    command = args[0] if args else ""
    if command == "enable":
        enable()
    elif command == "run" and len(args) == 2:
        sys.exit(ssh(args[1]).returncode)
    elif command == "upload" and len(args) == 3:
        upload(args[1], args[2])
        print(f"{args[1]} -> {args[2]}")
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
