"""Read the live 6WB's RAM (the shared vehicle.ram file) without touching the guest.

    python3 -m nbte.emu.sixwb hudgate        HUD navigation gate inputs (why nav arrows do or do not show on the HUD)
    python3 -m nbte.emu.sixwb read ADDR N    N bytes at a KSEG0 address, hex

Firmware BO03 007_003_005. HimNaviFormat_FormatHudConfig sets HudNavi = 1 only when HudNaviEnable & 4
(Blk3003 byte 0 bit 0, unpacked bit-reversed), HudEnable & 2 (Blk3003 byte 5) and HudSelection == 0x4010 (PDU 0xf5).
"""
import mmap
import struct
import sys

from nbte.emu import runs

KSEG0 = 0x80000000

HUD_GATE = [  # (label, address, struct format, what the gate needs)
    ("NaviEnable", 0x80A2713D, "B", ""),
    ("HudNaviEnable", 0x80A2713E, "B", "needs bit 0x04"),
    ("HudEnable", 0x80A2713F, "B", "needs bit 0x02"),
    ("HudSelection", 0x80A27158, "<H", "needs 0x4010"),
    ("KombiSelection", 0x80A2715A, "<H", ""),
    ("HudNavi", 0x80A27150, "<I", "1 = nav on HUD"),
    ("display state", 0x80A27190, "<I", ""),
]


class Ram:
    """Read-only view of the 6WB RAM; addresses are KSEG0 (0x80000000 = offset 0)."""

    def __init__(self, path=None):
        self.path = path or runs.vehicle_ram()
        with open(self.path, "rb") as f:
            self.map = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)

    def read(self, address, length):
        return self.map[address - KSEG0:address - KSEG0 + length]

    def value(self, address, fmt):
        return struct.unpack_from(fmt, self.map, address - KSEG0)[0]


def hud_gate(ram):
    """[(label, value, hint)] of the HUD navigation gate."""
    return [(label, ram.value(address, fmt), hint) for label, address, fmt, hint in HUD_GATE]


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    command = args[0] if args else ""
    if command == "hudgate":
        ram = Ram()
        print(ram.path)
        for label, value, hint in hud_gate(ram):
            print(f"{label:15} {value:#06x}" + (f"  ({hint})" if hint else ""))
    elif command == "read" and len(args) == 3:
        print(Ram().read(int(args[1], 16), int(args[2], 0)).hex())
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
