#!/usr/bin/env python3
"""Check that every symbol our HMI plugins import resolves in the firmware.

    python3 -m nbte.check_symbols                 build c/header_probe.cpp as a plugin and check it
                                                  (covers the whole header)
    python3 -m nbte.check_symbols PLUGIN...       also check already built plugins (e.g. ../UiLab/build/UiLab)
    python3 -m nbte.check_symbols --no-probe P..  check only the given plugins

Resolution rules (HmiMain3D dlopens the plugin into its own process):
  bmw::*          defined (T/W) in libAppFramework.A.so or libCoreFramework.A.so - the libraries the plugin NEEDs
  C++ runtime     defined in rootfs/lib/libstdc++.so.6 (or another firmware library)
  libc            libc.so.3 lives in the boot IFS, not in the extracted rootfs: accepted when a firmware program or
                  library imports the symbol (every one of them links the same libc.so.3, so it provides it),
                  reported separately
Exit status 1 when any symbol stays unresolved.
"""
import argparse
import glob
import os
import subprocess
import sys
import tempfile

SDK_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "c")
LLVM_NM = os.environ.get("QNX_LLVM_BIN", os.path.join(SDK_DIR, ".toolchain", "llvm", "bin")) + "/llvm-nm"
FRAMEWORK_LIBS = ("libAppFramework.A.so", "libCoreFramework.A.so")
DEFINED_TYPES = set("TWVDBRiu")


def firmware_lib_dir():
    """The firmware's HMI library folder: QNX_FW_LIB, else the unpacked rootfs of the local emulator."""
    configured = os.environ.get("QNX_FW_LIB")
    if configured:
        return configured
    found = sorted(glob.glob(os.path.expanduser("~/.cache/idrive6/firmware/.generations/*/rootfs/opt/hmi/ID5/lib")))
    if not found:
        sys.exit("check_symbols: no firmware rootfs (set QNX_FW_LIB to .../rootfs/opt/hmi/ID5/lib)")
    return found[0]


def nm_dynamic(path, undefined):
    """Dynamic symbols of an ELF: {name: type} (defined) or a set of names (undefined)."""
    flag = "--undefined-only" if undefined else "--defined-only"
    out = subprocess.run([LLVM_NM, "-D", flag, path], capture_output=True, text=True)
    if out.returncode:
        raise RuntimeError(f"llvm-nm failed on {path}: {out.stderr.strip()}")
    if undefined:
        return {line.split()[-1] for line in out.stdout.splitlines() if line.strip()}
    symbols = {}
    for line in out.stdout.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in DEFINED_TYPES:
            symbols.setdefault(parts[2], parts[1])
    return symbols


def demangle(names):
    """{mangled name: readable C++ name}; the names unchanged when the llvm tool gives no answer."""
    tool = os.path.join(os.path.dirname(LLVM_NM), "llvm-c++filt")
    if not os.path.exists(tool):
        tool = os.path.join(os.path.dirname(LLVM_NM), "llvm-cxxfilt")
    out = subprocess.run([tool], input="\n".join(names), capture_output=True, text=True).stdout.splitlines()
    return dict(zip(names, out)) if len(out) == len(names) else {n: n for n in names}


def firmware_imports(rootfs):
    """Every symbol a firmware ELF (program or library) imports: the libc.so.3 they all link provides it."""
    imports = set()
    for folder in ("lib", "usr/lib", "bin", "usr/bin", "sbin", "usr/sbin", "opt/hmi/ID5/bin", "opt/hmi/ID5/lib"):
        for path in glob.glob(os.path.join(rootfs, folder, "*")):
            if not os.path.isfile(path) or os.path.islink(path):
                continue
            with open(path, "rb") as elf:
                if elf.read(4) != b"\x7fELF":
                    continue
            try:
                imports |= nm_dynamic(path, True)
            except RuntimeError:
                continue
    return imports


class FirmwareIndex:
    """What the firmware offers a plugin: the exports of the framework libraries, of the other libraries, and
    the libc symbols the firmware's programs and libraries import."""

    def __init__(self, lib_dir):
        rootfs = os.path.abspath(os.path.join(lib_dir, "..", "..", "..", ".."))
        self.framework = {}
        for name in FRAMEWORK_LIBS:
            for sym, kind in nm_dynamic(os.path.join(lib_dir, name), False).items():
                self.framework.setdefault(sym, f"{name} ({kind})")
        self.other = {}
        extra = sorted(glob.glob(os.path.join(lib_dir, "*.so*"))) + [
            os.path.join(rootfs, "lib", n) for n in ("libstdc++.so.6", "libm.so.2", "libcpp.so.4")]
        for path in extra:
            if os.path.basename(path) in FRAMEWORK_LIBS or not os.path.isfile(path):
                continue
            try:
                for sym, kind in nm_dynamic(path, False).items():
                    self.other.setdefault(sym, f"{os.path.basename(path)} ({kind})")
            except RuntimeError:
                continue
        self.process_imports = firmware_imports(rootfs)

    def resolve(self, sym):
        """(category, where) or (None, reason)."""
        is_bmw = sym.startswith(("_ZN3bmw", "_ZNK3bmw"))
        if sym in self.framework:
            return "bmw" if is_bmw else "runtime", self.framework[sym]
        if is_bmw:
            return None, "not exported by libAppFramework / libCoreFramework"
        if sym in self.other:
            return "runtime", self.other[sym]
        if sym in self.process_imports:
            return "libc", "libc.so.3 (imported by firmware programs / libraries)"
        return None, "not found in firmware libraries nor imported by any firmware program or library"


def build_probe(work):
    """Builds header_probe.cpp, a plugin that uses every declaration of bmw_pluginapp.hpp; returns its path."""
    out = os.path.join(work, "header_probe.so")
    script = (f'source "{SDK_DIR}/qnx-build.sh" && '
              f'qnx_plugin "{out}" libheaderprobe.so "{SDK_DIR}/header_probe.cpp"')
    result = subprocess.run(["bash", "-c", script], capture_output=True, text=True, env=dict(os.environ, TMPDIR=work))
    if result.returncode:
        sys.exit(f"check_symbols: probe build failed\n{result.stdout}{result.stderr}")
    return out


def check(path, index):
    """Prints where each imported symbol of the plugin comes from; returns how many the firmware lacks."""
    undefined = sorted(nm_dynamic(path, True))
    names = demangle(undefined)
    failures = 0
    counts = {"bmw": 0, "runtime": 0, "libc": 0}
    print(f"== {path}: {len(undefined)} imported symbols")
    for sym in undefined:
        category, where = index.resolve(sym)
        if category is None:
            failures += 1
            print(f"  MISSING  {names[sym]}  [{sym}]: {where}")
            continue
        counts[category] += 1
        if category == "bmw":
            print(f"  ok       {names[sym]}  <- {where}")
    print(f"  bmw {counts['bmw']}, C++ runtime {counts['runtime']}, libc {counts['libc']}, missing {failures}")
    return failures


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("plugins", nargs="*", help="built plugin ELF files to check as well")
    parser.add_argument("--no-probe", action="store_true", help="do not build and check the header probe")
    args = parser.parse_args(argv)
    index = FirmwareIndex(firmware_lib_dir())
    failures = 0
    with tempfile.TemporaryDirectory(prefix="symcheck.") as work:
        targets = ([] if args.no_probe else [build_probe(work)]) + args.plugins
        if not targets:
            parser.error("nothing to check")
        for path in targets:
            failures += check(path, index)
    print("RESULT:", "all symbols resolve" if not failures else f"{failures} unresolved symbol(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
