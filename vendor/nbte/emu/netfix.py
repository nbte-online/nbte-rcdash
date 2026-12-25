"""Brings the emulated head unit's network back without a reboot, over the serial console. [emulator]

    python3 -m nbte.emu.netfix             look at the chain and restart only what is missing
    python3 -m nbte.emu.netfix --check     only look; exit status 1 when a link is missing

The guest's SSH hangs on a chain: USB host driver (io-usb) -> network stack on the emulated USB adapter (io-pkt with
the prefix /idrive) -> address and route on ecm0 -> inetd -> sshd. When one link dies SSH is gone, but the HMI and
the serial console go on, so the chain is repaired through the console. tools/emu.py net-fix is the same thing.
"""
import subprocess
import sys

from nbte.emu import guest, runs

GATEWAY = "160.48.199.253"
LINKS = ("usb", "stack", "address", "inetd")
# "[i]netd" keeps grep from finding itself; each probe prints its name only when the link is there
PROBES = ("test -e /dev/io-usb/io-usb && echo LINK-usb",
          # the socket outlives the adapter: a stack that lost ecm0 has to be started again, an address does not help
          "test -e /idrive/dev/socket && SOCK=/idrive ifconfig ecm0 >/dev/null 2>&1 && echo LINK-stack",
          "test -e /idrive/dev/socket && SOCK=/idrive ifconfig ecm0 | grep -q %s && echo LINK-address"
          % guest.GUEST_ADDRESS,
          "pidin ar | grep -q '[i]netd' && echo LINK-inetd")
# The console cuts long lines, so the options go through short shell variables. Values as the firmware starts them;
# `on -d` detaches a program, which otherwise ends together with the console session.
REPAIRS = {
    "usb": ("slay -f -s KILL io-usb; sleep 1",
            "U=ioport=0x4a064c00,irq=109,num_itd=256,portd",
            "on -d io-usb -c -d hb-ehci-omap3 $U; waitfor /dev/io-usb/io-usb 10; sleep 3"),
    "stack": ("slay -f -s KILL io-pkt-v4-hc; sleep 1",
              "E='/lib/devnp-ecm.so path=/dev/io-usb/io-usb,busnum=0,devnum=1'",
              "T=stacksize=16384,mclbytes=4096,enmap=0",
              "T=$T,pkt_typed_mem=/ram/dma/sysram,prefix=/idrive",
              "on -d io-pkt-v4-hc -i1 -S -d $E -ptcpip $T; waitfor /idrive/dev/socket 10"),
    "address": ("export SOCK=/idrive; ifconfig ecm0 %s/24 up" % guest.GUEST_ADDRESS,
                "route add default %s; unset SOCK" % GATEWAY),
    "inetd": ("slay -f inetd sshd; sleep 1", "export SOCK=/idrive; on -d inetd; unset SOCK"),
}


def missing_links(console_text):
    """The links of the chain whose probe did not answer, in the order they have to be repaired."""
    return [link for link in LINKS if "LINK-" + link not in console_text]


def repair_commands(missing):
    """Console commands for the first missing link and everything that stands on it."""
    if not missing:
        return []
    first = min(LINKS.index(link) for link in missing)
    return [command for link in LINKS[first:] for command in REPAIRS[link]]


def console(commands):
    """What the guest's serial shell printed for the commands; they share one shell session."""
    shell = runs.BIMMULATOR / "tools/guest-shell.py"
    guest.free_console()
    done = subprocess.run([sys.executable, str(shell), "--sock", str(runs.SERIAL_SOCKET), *commands],
                          capture_output=True, text=True, timeout=30 + 25 * len(commands))
    if done.returncode:
        raise RuntimeError("the guest's serial console does not answer")
    # the tool repeats every command with "$ " in front: only the answers count
    return "\n".join(line for line in done.stdout.splitlines() if not line.startswith("$ "))


def look():
    """The missing links of the running guest."""
    text = console(("echo LINK-console",) + PROBES)
    if "LINK-console" not in text:
        raise RuntimeError("the guest's serial console does not answer")
    return missing_links(text)


def repair():
    """Restarts what is missing and opens SSH again; (links that were missing, links still missing)."""
    before = look()
    if not before:
        return [], []
    console(repair_commands(before))
    # the shared SSH connection still points at the dead stack
    subprocess.run(["ssh", *guest.SSH_OPTIONS, "-O", "exit", "root@127.0.0.1"], capture_output=True)
    after = look()
    if not after:
        guest.enable()
    return before, after


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    if args not in ([], ["--check"]):
        raise SystemExit(__doc__)
    try:
        before, after = (look(), None) if args else repair()
    except (RuntimeError, OSError, subprocess.SubprocessError) as error:
        raise SystemExit("guest network: %s" % error) from error
    if not before:
        print("guest network: every link is there")
        return 0
    print("guest network: missing " + ", ".join(before))
    if after is None:
        return 1
    print("guest network: " + ("still missing " + ", ".join(after) if after else "repaired"))
    return 1 if after else 0


if __name__ == "__main__":
    sys.exit(main())
