#!/usr/bin/env bash
# Compile once and update the boards over WiFi.
#   ./flash_ota.sh [left|right]     (default: both at the same time)
# The boards must be switched on and in the home network, see README.md.
set -euo pipefail
cd "$(dirname "$0")"
source ./flash_common.sh

case "${1:-both}" in
  both)       SIDES=(left right) ;;
  left|right) SIDES=("$1") ;;
  *) echo "Usage: $0 [left|right]" >&2; exit 2 ;;
esac

# Firmware without the WiFi password would lock us out until the next USB flash.
if ! find_secrets; then
  echo "Fill in wifi_secrets.h first (template: wifi_secrets.example.h)." >&2
  exit 1
fi
OTA_PASSWORD=$(sed -n 's/^#define WIFI_OTA_PASSWORD *"\(.*\)".*/\1/p' wifi_secrets.h)

OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
stage_sketch
arduino-cli compile --fqbn "$FQBN" --output-dir "$OUT" "$SKETCH"
CORE=$(arduino-cli compile --fqbn "$FQBN" --show-properties=expanded "$SKETCH" |
       sed -n 's/^runtime\.platform\.path=//p')

PIDS=()
for side in "${SIDES[@]}"; do
  python3 "$CORE/tools/espota.py" -i "kitty-$side.local" -a "$OTA_PASSWORD" \
    -f "$OUT/esp32-kitty-augen.ino.bin" > "$OUT/$side.log" 2>&1 &
  PIDS+=($!)
  echo "Updating kitty-$side.local ..."
done

STATUS=0
for i in "${!SIDES[@]}"; do
  side="${SIDES[$i]}"
  if wait "${PIDS[$i]}"; then
    echo "$side: done, the board restarts"
  else
    echo "$side: FAILED" >&2
    sed 's/^/  /' "$OUT/$side.log" >&2
    STATUS=1
  fi
done
exit $STATUS
