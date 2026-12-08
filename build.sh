#!/usr/bin/env bash
# Build RCDash: the QNX server (rcdash-qnx), the HMI screen plugin (libRCDash.so -> RCDash), stage the plugin
# folder. Host build for tests: build/rcdash-host and build/rcd_line_host (line/screen checks).
set -euo pipefail
cd "$(dirname "$0")"
source vendor/nbte/c/qnx-build.sh
mkdir -p build
cp src/rcd_line.h src/rcd_line.c esp32/rcdash_esp32/      # the Arduino sketches build their own copies
cp src/rcd_line.h src/rcd_line.c esp32/rcdash_esp32/rcd_monitor.h vendor/esp32/
qnx_exe build/rcdash-qnx src/rcdash.c src/rcd_line.c
HOSTCC=(cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror -I vendor/nbte/c -I src)
"${HOSTCC[@]}" src/rcdash.c src/rcd_line.c -o build/rcdash-host
"${HOSTCC[@]}" tests/line_host.c src/rcd_line.c -o build/rcd_line_host
echo "built build/rcdash-host, build/rcd_line_host (host test builds)"
cc -std=c11 -Wall -Wextra -Werror -I vendor/nbte/c -I src -c src/rcd_line.c -o build/rcd_line_host.o
c++ -std=c++11 -Wall -Wextra -Werror -I vendor/nbte/c -I src -I esp32/rcdash_esp32 tests/proto_host.cpp build/rcd_line_host.o -o build/proto_host
echo "built build/proto_host (ESP32 protocol logic on the host)"
OUT=${1:-../../packages/RCDash}
qnx_plugin build/RCDash libRCDash.so src/rcdash_app.cpp
mkdir -p "$OUT"
cp build/RCDash build/rcdash-qnx res/RCDash.xml res/RCDash.manifest res/nbtapp.ini "$OUT/"
sed -n 's/^#define RCD_APP_VERSION "\(.*\)"/\1/p' src/rcdash_app.cpp > "$OUT/version.txt"
chmod 755 "$OUT/RCDash" "$OUT/rcdash-qnx"
echo "staged in $OUT"
