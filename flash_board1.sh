#!/usr/bin/env bash
# Compile, upload, and monitor the FIRST ESP32 board listed by arduino-cli.
# Run this in one terminal; run flash_board2.sh in another to drive both eyes.
set -euo pipefail

cd "$(dirname "$0")"
source ./flash_common.sh

PORT=$(arduino-cli board list | awk '/ESP32 Family Device/{print $1; exit}')
if [ -z "${PORT:-}" ]; then
  echo "No ESP32 Family Device found. Plug a board in and try again." >&2
  exit 1
fi

echo "Board 1 -> $PORT"
find_secrets || echo "wifi_secrets.h is not filled in: no updates over WiFi" >&2
stage_sketch
arduino-cli compile --fqbn "$FQBN" "$SKETCH"
arduino-cli upload  --fqbn "$FQBN" -p "$PORT" "$SKETCH"
exec arduino-cli monitor -p "$PORT" -c baudrate=115200
