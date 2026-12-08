"""Static helpers for the 6WB GSS firmware image (BO03 007_003_005, MIPS little endian).

    python3 -m nbte.emu.gss dis ADDR [N]    disassemble N instructions (llvm-mc), calls annotated with names
    python3 -m nbte.emu.gss sym NAME        symbols whose name contains NAME
    python3 -m nbte.emu.gss addr ADDR       function containing ADDR (nearest symbol below)
    python3 -m nbte.emu.gss xref ADDR       jal calls to ADDR
    python3 -m nbte.emu.gss dref ADDR       data words equal to ADDR (function pointer tables)
    python3 -m nbte.emu.gss str ADDR        C string at ADDR
"""
import bisect
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

IMAGE = Path(os.environ.get("NBTE_GSS_IMAGE", Path.home() /
                            ".cache/idrive6/firmware/bo03-007_003_005/swfl_00003e5b-bf400000.bin"))
LOAD_ADDRESS = 0x7FFFFB00        # virtual address of file offset 0
CODE_START = 0x80001000
SYMBOL_MARK = b"\x00\x00\x05\x00\x00\x00\x00\x00"   # symbol record: mark, name pointer, function address
TOOLCHAIN_BIN = Path(__file__).resolve().parent.parent / "c" / ".toolchain" / "llvm" / "bin"    # as qnx-build.sh
LLVM_MC = os.environ.get("NBTE_LLVM_MC") or shutil.which("llvm-mc") or str(
    Path(os.environ.get("QNX_LLVM_BIN", TOOLCHAIN_BIN)) / "llvm-mc")


class Firmware:
    """The 6WB firmware image as bytes with its load address: words, strings and symbol names by address."""

    def __init__(self, data, load_address=LOAD_ADDRESS):
        self.data = data
        self.load_address = load_address
        self._symbols = None

    @classmethod
    def load(cls, path=IMAGE):
        return cls(Path(path).read_bytes())

    def offset(self, address):
        return address - self.load_address

    def address(self, offset):
        return offset + self.load_address

    def end(self):
        return self.address(len(self.data))

    def word(self, address):
        return struct.unpack_from("<I", self.data, self.offset(address))[0]

    def string(self, address):
        start = self.offset(address)
        return self.data[start:self.data.index(b"\0", start)].decode("latin1")

    def symbols(self):
        """Sorted [(address, name)] from the image's own symbol table records."""
        if self._symbols is None:
            found = []
            for match in re.finditer(re.escape(SYMBOL_MARK), self.data):
                offset = match.start()
                if offset % 4 or offset + 16 > len(self.data):
                    continue
                name_pointer, function = struct.unpack_from("<II", self.data, offset + 8)
                if CODE_START <= name_pointer < self.end() and CODE_START <= function < self.end():
                    try:
                        found.append((function, self.string(name_pointer)))
                    except ValueError:
                        pass
            self._symbols = sorted(found)
        return self._symbols

    def name_of(self, address):
        symbols = self.symbols()
        i = bisect.bisect_right([a for a, _ in symbols], address) - 1
        return f"{symbols[i][1]}+{address - symbols[i][0]:#x}" if i >= 0 else "?"

    def calls_to(self, target):
        """Addresses of jal instructions that call target."""
        jal = 0x0C000000 | ((target >> 2) & 0x3FFFFFF)
        return [self.address(o) for o in range(0, len(self.data) - 3, 4)
                if struct.unpack_from("<I", self.data, o)[0] == jal]

    def words_equal(self, value):
        """Aligned addresses holding value (pointer tables)."""
        needle, found, o = struct.pack("<I", value), [], self.data.find(struct.pack("<I", value))
        while o >= 0:
            if o % 4 == 0:
                found.append(self.address(o))
            o = self.data.find(needle, o + 1)
        return found

    def disassemble(self, address, count=40):
        """[line] of llvm-mc output, calls annotated, symbol labels inserted."""
        words = self.data[self.offset(address):self.offset(address) + 4 * count]
        text = " ".join(f"0x{b:02x}" for b in words)
        result = subprocess.run([LLVM_MC, "--disassemble", "-triple=mips64el", "-mcpu=mips64r2"], input=text,
                                capture_output=True, text=True, check=True)
        instructions = [line.strip() for line in result.stdout.splitlines()
                        if line.strip() and not line.strip().startswith(".text")]
        labels = dict(self.symbols())
        lines = []
        for i, instruction in enumerate(instructions):
            at = address + 4 * i
            call = re.match(r"jal\s+(\d+)", instruction)
            if call:
                instruction += f"    ; {self.name_of((at & 0xF0000000) | int(call.group(1)))}"
            if at in labels:
                lines.append(f"{labels[at]}:")
            lines.append(f"{at:08x}: {self.word(at):08x}  {instruction}")
        return lines


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    if len(args) < 2:
        raise SystemExit(__doc__)
    command, argument = args[0], args[1]
    firmware = Firmware.load()
    if command == "dis":
        print("\n".join(firmware.disassemble(int(argument, 16), int(args[2]) if len(args) > 2 else 40)))
    elif command == "sym":
        for address, name in firmware.symbols():
            if argument.lower() in name.lower():
                print(f"{address:08x} {name}")
    elif command == "addr":
        print(firmware.name_of(int(argument, 16)))
    elif command == "str":
        print(firmware.string(int(argument, 16)))
    elif command == "xref":
        for address in firmware.calls_to(int(argument, 16)):
            print(f"{address:08x} jal  in {firmware.name_of(address)}")
    elif command == "dref":
        for address in firmware.words_equal(int(argument, 16)):
            print(f"{address:08x}  ({firmware.name_of(address)})")
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
