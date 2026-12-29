#!/usr/bin/env bash
# Compiles mic_test.ino and puts it on a board: the first one found, or the given port.
#   tools/mic_test/flash.sh [/dev/cu.usbmodemXXXX]
# It replaces the eyes. To get them back: ./flash_board1.sh (or 2) in the repo root.
set -euo pipefail

FQBN="esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc,FlashMode=qio,FlashSize=16M,PSRAM=opi,PartitionScheme=huge_app"
cd "$(dirname "$0")"

PORT="${1:-$(arduino-cli board list | awk '/ESP32 Family Device/{print $1; exit}')}"
if [ -z "$PORT" ]; then
  echo "No ESP32 Family Device found. Plug a board in and try again." >&2
  exit 1
fi
echo "mic_test -> $PORT"
arduino-cli compile --fqbn "$FQBN" .
arduino-cli upload  --fqbn "$FQBN" -p "$PORT" .
