#!/usr/bin/env bash
# emu-push.sh - copy the staged RCDash plugin into the RUNNING emulator (ssh hostfwd 127.0.0.1:2222, the documented
# root password) and compare checksums. Emulator only; for a car use apps/install-to-car.sh.
#   emu-push.sh            push packages/RCDash
#   emu-push.sh ssh CMD    run a command in the guest
set -euo pipefail
SRC=${RCDASH_STAGE:-$(cd "$(dirname "$0")/../../../packages/RCDash" && pwd)}
DEST=/var/opt/hmi/data/ID5/Plugins/RCDash
ASK=$(mktemp "${TMPDIR:-/tmp}/rcd-askpass.XXXXXX")
trap 'rm -f "$ASK"' EXIT
printf '#!/bin/sh\necho %s\n' "'ts&SK412'" > "$ASK"; chmod 700 "$ASK"
g() { SSH_ASKPASS="$ASK" SSH_ASKPASS_REQUIRE=force DISPLAY=:0 timeout 60 ssh -p 2222 -o LogLevel=ERROR \
        -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedAlgorithms=+ssh-rsa -o UserKnownHostsFile=/dev/null \
        -o StrictHostKeyChecking=no root@127.0.0.1 "$@"; }
if [[ ${1:-} == ssh ]]; then shift; g "$*"; exit; fi
g "if [ -f /dev/shmem/rcdash/rcdash.pid ]; then $DEST/rcdash-qnx stop; fi; mkdir -p $DEST" || true
for f in RCDash rcdash-qnx RCDash.xml RCDash.manifest; do g "cat > $DEST/$f.part && mv -f $DEST/$f.part $DEST/$f" < "$SRC/$f"; done   # .part + mv: new inode, QNX caches dlopen-ed images
g "chmod 755 $DEST/RCDash $DEST/rcdash-qnx"
bad=0
for f in RCDash rcdash-qnx RCDash.xml RCDash.manifest; do      # read back over ssh (the guest has no cksum)
  if g "cat $DEST/$f" | cmp -s - "$SRC/$f"; then :; else echo "MISMATCH $f"; bad=1; fi
done
[[ $bad == 0 ]] && echo "pushed + read-back verified: $DEST"
exit $bad
