#!/usr/bin/env bash
# Compile, upload, and monitor the SECOND ESP32 board listed by arduino-cli.
# Run flash_board1.sh in another terminal first (or in parallel) to drive
# both eyes.
set -euo pipefail

cd "$(dirname "$0")"
source ./flash_common.sh

PORT=$(arduino-cli board list | awk '/ESP32 Family Device/{n++; if(n==2){print $1; exit}}')
if [ -z "${PORT:-}" ]; then
  echo "Second ESP32 Family Device not found. Plug both boards in and try again." >&2
  exit 1
fi

echo "Board 2 -> $PORT"
find_secrets || echo "wifi_secrets.h is not filled in: no updates over WiFi" >&2
stage_sketch
arduino-cli compile --fqbn "$FQBN" "$SKETCH"
arduino-cli upload  --fqbn "$FQBN" -p "$PORT" "$SKETCH"
exec arduino-cli monitor -p "$PORT" -c baudrate=115200
