#!/usr/bin/env bash
# Compiles mic_test.ino and puts it on a board: the first one found, or the given port.
#   tools/mic_test/flash.sh [/dev/cu.usbmodemXXXX]
# It replaces the eyes and has no WiFi. To get the eyes back, over USB only:
# ./flash_board1.sh (or 2) in the repo root.
set -euo pipefail

cd "$(dirname "$0")/../.."
source ./flash_common.sh  # same partitions as the eyes

PORT="${1:-$(arduino-cli board list | awk '/ESP32 Family Device/{print $1; exit}')}"
if [ -z "$PORT" ]; then
  echo "No ESP32 Family Device found. Plug a board in and try again." >&2
  exit 1
fi
echo "mic_test -> $PORT"
# The detection and the microphone driver belong to the eyes; arduino-cli wants all in one folder.
SKETCH=build/mic_test
mkdir -p "$SKETCH"
rsync -a --delete tools/mic_test/mic_test.ino tools/mic_test/packet.h partitions.csv \
  {beat_detector,song_structure,es7210}.{h,cpp} "$SKETCH/"
compile_sketch
arduino-cli upload --fqbn "$FQBN" -p "$PORT" "$SKETCH"
