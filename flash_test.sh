#!/bin/bash
# Flash bootloader + test_OTA_app A/B slots + META via OpenOCD.
# st-flash 1.9.0's loader fails on this board; OpenOCD is reliable.
#
# Usage:
#   ./flash_test.sh                 # good A + good B, META trial A
#   SLOT=B STATE=confirmed ./flash_test.sh
#   CORRUPT=A ./flash_test.sh       # corrupt slot A image (rollback test)

set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"

OCD_IFACE="${OCD_IFACE:-interface/stlink.cfg}"
OCD_TARGET="${OCD_TARGET:-target/stm32f4x.cfg}"
APP_DIR="test_OTA_app"

BOOT_BIN="OTA-bootloader/build/OTA-bootloader.bin"
APP_A_BIN="$APP_DIR/build/A/test_OTA_app-A-slot.bin"
APP_B_BIN="$APP_DIR/build/B/test_OTA_app-B-slot.bin"
META_OUT="$APP_DIR/build/meta-${SLOT:-A}-${STATE:-trial}.bin"

# Optional: SLOT=A|B STATE=trial|confirmed|rolled_back CORRUPT=none|A|B
SLOT="${SLOT:-A}"
STATE="${STATE:-trial}"
CORRUPT="${CORRUPT:-none}"

die() {
  echo "error: $*" >&2
  exit 1
}

need() {
  [[ -f "$1" ]] || die "missing $1"
}

command -v openocd >/dev/null || die "openocd not found in PATH"
command -v python3 >/dev/null || die "python3 not found in PATH"
command -v make >/dev/null || die "make not found in PATH"

# Build both slot images so we never flash a stale binary
echo "==> building $APP_DIR slot A and B"
make -C "$APP_DIR" both

need "$BOOT_BIN"
need "$APP_A_BIN"
need "$APP_B_BIN"
[[ -f "$APP_DIR/scripts/make_meta.py" ]] || die "missing $APP_DIR/scripts/make_meta.py"

# Optional corruption for rollback test
if [[ "$CORRUPT" == "A" || "$CORRUPT" == "B" ]]; then
  GOOD_BIN="$APP_A_BIN"
  [[ "$CORRUPT" == "B" ]] && GOOD_BIN="$APP_B_BIN"
  BAD_BIN="${GOOD_BIN%-slot.bin}-slot-corrupt.bin"
  echo "==> corrupting slot $CORRUPT"
  python3 "$APP_DIR/scripts/corrupt_image.py" --in "$GOOD_BIN" --out "$BAD_BIN"
  if [[ "$CORRUPT" == "A" ]]; then APP_A_BIN="$BAD_BIN"; else APP_B_BIN="$BAD_BIN"; fi
fi

echo "==> generating META (slot=$SLOT state=$STATE)"
python3 "$APP_DIR/scripts/make_meta.py" \
  --slot "$SLOT" \
  --state "$STATE" \
  --out "$META_OUT"

flash() {
  local file="$1"
  local addr="$2"
  echo "==> programming $file @ $addr"
  openocd -f "$OCD_IFACE" -f "$OCD_TARGET" \
    -c "program $file $addr verify reset exit"
}

flash "$BOOT_BIN"  0x08000000
flash "$APP_A_BIN" 0x08010000
flash "$APP_B_BIN" 0x08040000
flash "$META_OUT"  0x0800C000

echo "done."
