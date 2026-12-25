#!/usr/bin/env bash
# qnx-build.sh - build QNX 6.5 ARM (OMAP5, NBT Evo) executables and plugin libraries with stock clang + lld,
# no QNX SDP. Source this file, then call:
#
#   qnx_exe   OUT  SRC...        executable: own crt0, NEEDED libc.so.3 (+ libsocket.so.3 when used, or always
#                                with QNX_LINK_SOCKET=1: firmware libraries opened by dlopen that call socket()
#                                without listing libsocket, e.g. libsys_dsi_servicebroker)
#   qnx_lib   OUT SONAME SRC...  plain shared library, NEEDED libc.so.3 only (a program dlopens it, e.g. the
#                                nbte_screen_id.c Screen shim given as BDFS_SCREEN_LIB)
#   qnx_plugin OUT SONAME SRC... shared library for HmiMain3D (C++ PluginApp, links the firmware's
#                                libAppFramework.A.so / libCoreFramework.A.so for the bmw:: symbols)
#
# The car's libc.so.3 lives in the boot IFS, so we link against stub libraries that only carry the
# needed symbol names (generated from the objects' undefined symbols); ldqnx.so.2 binds the real ones.
# -mno-unaligned-access: QNX runs with alignment checking on, a merged unaligned strh/ldrd is SIGBUS.
set -euo pipefail

SDK_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# Toolchain: .toolchain/{clang,lld,llvm} next to this file are nix GC roots (nix build --out-link), so a nix GC does not take
# them away. Recreate with:  nix build --out-link .toolchain/lld nixpkgs#llvmPackages_21.lld  (same for clang, llvm)
_QNX_TC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/.toolchain"
QNX_CLANG="${QNX_CLANG:-$_QNX_TC/clang/bin/clang}"
QNX_LLD="${QNX_LLD:-$_QNX_TC/lld/bin/ld.lld}"
QNX_LLVM_BIN="${QNX_LLVM_BIN:-$_QNX_TC/llvm/bin}"
for _t in "$QNX_CLANG" "$QNX_LLD" "$QNX_LLVM_BIN"; do
    [[ -e "$_t" ]] || { echo "qnx-build: missing $_t - see the toolchain note in sdk/qnx-build.sh" >&2; return 1 2>/dev/null || exit 1; }
done
# Firmware libraries to link plugins against (from the extracted rootfs, never committed).
QNX_FW_LIB="${QNX_FW_LIB:-$(ls -d "$HOME"/.cache/idrive6/firmware/.generations/*/rootfs/opt/hmi/ID5/lib 2>/dev/null | head -1)}"

QNX_CFLAGS=(--target=armv7-none-eabi -mcpu=cortex-a15 -mno-unaligned-access -mfloat-abi=soft -fno-short-enums -fPIC -ffreestanding
            -fno-stack-protector -fno-builtin -O2 -Wall -Wextra -DQNX_TARGET -I"$SDK_DIR")
QNX_CXXFLAGS=("${QNX_CFLAGS[@]}" -std=c++11 -fno-exceptions -fno-rtti -fno-threadsafe-statics -nostdinc++)

# Symbols that live in libsocket.so.3 on QNX 6.5 (everything else: libc.so.3).
QNX_SOCKET_SYMS="socket bind listen accept connect setsockopt getsockopt getsockname getpeername shutdown
recv recvfrom send sendto inet_addr inet_aton inet_ntoa inet_ntop inet_pton gethostbyname htons htonl"

_qnx_compile() {   # OBJ SRC
    case "$2" in
        *.S)   "$QNX_CLANG" "${QNX_CFLAGS[@]}" -c "$2" -o "$1" ;;
        *.cpp) "$QNX_CLANG" "${QNX_CXXFLAGS[@]}" -c "$2" -o "$1" ;;
        *)     "$QNX_CLANG" "${QNX_CFLAGS[@]}" -std=c11 -c "$2" -o "$1" ;;
    esac
}

_qnx_stub() {      # OUT.so SONAME SYMS...   one dummy function per symbol
    local out=$1 soname=$2; shift 2
    local src="$out.c"
    : > "$src"
    for s in "$@"; do echo "void $s(void){}" >> "$src"; done
    "$QNX_CLANG" --target=armv7-none-eabi -mfloat-abi=soft -fPIC -ffreestanding -fno-builtin -w -c "$src" -o "$out.o"
    "$QNX_LLD" -m armelf -shared -soname "$soname" -o "$out" "$out.o"
}

qnx_exe() {        # OUT SRC...
    local out=$1; shift
    local tmp; tmp="$(mktemp -d "${TMPDIR:-/tmp}/qnxexe.XXXXXX")"
    local objs=() i=0
    _qnx_compile "$tmp/crt0.o" "$SDK_DIR/crt0.S"
    for s in "$@" "$SDK_DIR/aeabi.c"; do i=$((i+1)); _qnx_compile "$tmp/o$i.o" "$s"; objs+=("$tmp/o$i.o"); done
    local undef libc_syms=(_init_libc exit) sock_syms=()
    undef=$("$QNX_LLVM_BIN/llvm-nm" -u "${objs[@]}" | awk 'NF==2{print $2} NF==1&&$1!~/:$/{print $1}' | sort -u)
    # the firmware's libc has no soft-float helpers: a double or float in the code links here and dies at the first
    # call on the unit (ldd: Unresolved symbol "__aeabi_i2d"); use integer / fixed-point math instead
    local soft; soft=$(printf '%s\n' $undef | grep -E '^__aeabi_(d|f|[a-z]*2[df]$)' | tr '\n' ' ' || true)
    if [[ -n "$soft" ]]; then
        echo "error: $out needs soft-float helpers the unit lacks: $soft" >&2
        rm -rf "${tmp:?}"
        return 1
    fi
    for s in $undef; do
        case " $(echo $QNX_SOCKET_SYMS) " in *" $s "*) sock_syms+=("$s") ;; *) libc_syms+=("$s") ;; esac
    done
    local libs=()
    _qnx_stub "$tmp/libc.so.3" libc.so.3 $(printf '%s\n' "${libc_syms[@]}" | sort -u)
    libs+=("$tmp/libc.so.3")
    if ((${#sock_syms[@]})); then
        _qnx_stub "$tmp/libsocket.so.3" libsocket.so.3 "${sock_syms[@]}"
        libs=("$tmp/libsocket.so.3" "${libs[@]}")
    elif [[ "${QNX_LINK_SOCKET:-0}" == 1 ]]; then
        _qnx_stub "$tmp/libsocket.so.3" libsocket.so.3 socket
        libs=(--no-as-needed "$tmp/libsocket.so.3" --as-needed "${libs[@]}")
    fi
    "$QNX_LLD" -m armelf --dynamic-linker /usr/lib/ldqnx.so.2 --hash-style=sysv -z max-page-size=0x1000 \
        --image-base=0x100000 -e _start --as-needed -o "$out" "$tmp/crt0.o" "${objs[@]}" "${libs[@]}"
    rm -rf "${tmp:?}"
    echo "built $out (QNX ARM executable)"
}

qnx_lib() {        # OUT SONAME SRC...
    local out=$1 soname=$2; shift 2
    local tmp; tmp="$(mktemp -d "${TMPDIR:-/tmp}/qnxlib.XXXXXX")"
    local objs=() i=0
    for s in "$@" "$SDK_DIR/aeabi.c"; do i=$((i+1)); _qnx_compile "$tmp/o$i.o" "$s"; objs+=("$tmp/o$i.o"); done
    local undef
    undef=$("$QNX_LLVM_BIN/llvm-nm" -u "${objs[@]}" | awk 'NF==2{print $2} NF==1&&$1!~/:$/{print $1}' | sort -u)
    _qnx_stub "$tmp/libc.so.3" libc.so.3 $undef
    "$QNX_LLD" -m armelf -shared -soname "$soname" --hash-style=sysv -z max-page-size=0x1000 \
        -o "$out" "${objs[@]}" "$tmp/libc.so.3"
    rm -rf "${tmp:?}"
    echo "built $out (QNX ARM shared library, soname $soname)"
}

qnx_plugin() {     # OUT SONAME SRC...
    local out=$1 soname=$2; shift 2
    [[ -n "$QNX_FW_LIB" && -f "$QNX_FW_LIB/libAppFramework.A.so" ]] || { echo "QNX_FW_LIB: no libAppFramework.A.so" >&2; return 1; }
    local tmp; tmp="$(mktemp -d "${TMPDIR:-/tmp}/qnxso.XXXXXX")"
    local objs=() i=0
    for s in "$@" "$SDK_DIR/aeabi.c"; do i=$((i+1)); _qnx_compile "$tmp/o$i.o" "$s"; objs+=("$tmp/o$i.o"); done
    # libc / libstdc++ symbols resolve inside HmiMain3D at dlopen time; NEEDED entries keep it explicit.
    _qnx_stub "$tmp/libc.so.3" libc.so.3 malloc
    _qnx_stub "$tmp/libstdcxx.so" libstdc++.so.6 _Znwj
    "$QNX_LLD" -m armelf -shared -soname "$soname" --hash-style=sysv -z max-page-size=0x1000 \
        --allow-shlib-undefined -rpath /opt/hmi/ID5/lib:/lib:/usr/lib -o "$out" "${objs[@]}" \
        "$QNX_FW_LIB/libAppFramework.A.so" "$QNX_FW_LIB/libCoreFramework.A.so" "$tmp/libstdcxx.so" "$tmp/libc.so.3"
    rm -rf "${tmp:?}"
    echo "built $out (QNX ARM plugin, soname $soname)"
}
