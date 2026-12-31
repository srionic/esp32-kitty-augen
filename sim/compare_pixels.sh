#!/usr/bin/env bash
# Checks that the working tree renders exactly the same pixels as an older commit.
#   sim/compare_pixels.sh [REF]     (default: main)
# Covers all eyes, both sides, gaze, pupil and blink, with and without rotation.
set -euo pipefail
cd "$(dirname "$0")/.."
REF="${1:-main}"
OUT=sim/build/pixels
rm -rf "$OUT"
mkdir -p "$OUT/old" "$OUT/new"
git archive "$REF" | tar -x -C "$OUT/old"
git ls-files -co --exclude-standard -- '*.h' '*.cpp' ':!sim' | tar -c -T - | tar -x -C "$OUT/new"

# Without music all eyes have to look as before.
FLAGS="-DMUSIC_DANCE=0 -std=gnu++17 -O2 -funsigned-char -Wall -Wno-unused-function -fsanitize=address,undefined -fno-sanitize-recover=undefined"
# Older commits add an offset to a null sclera when not rotated; harmless.
status=0
for rot in 1 0; do
  pids=()
  for v in old new; do
    d="$OUT/$v"
    sed -i.bak "s/^#define DISPLAY_ROTATE_CCW90 .*/#define DISPLAY_ROTATE_CCW90 $rot/" "$d/config.h"
    grep -q "^#define DISPLAY_ROTATE_CCW90 $rot" "$d/config.h"
    extra=""
    [ -f "$d/render_perf.cpp" ] && extra="$d/render_perf.cpp"
    [ -f "$d/fx_eyes.cpp" ] && extra="$extra $d/fx_eyes.cpp"
    [ -f "$d/fx_aurora.cpp" ] && extra="$extra $d/fx_aurora.cpp"
    [ -f "$d/fx_show.cpp" ] && extra="$extra $d/fx_show.cpp"
    [ -f "$d/music.cpp" ] && extra="$extra $d/fx_music.cpp $d/music.cpp $d/line_canvas.cpp"
    [ -f "$d/stage.cpp" ] && extra="$extra $d/stage.cpp $d/dance.cpp"
    [ -f "$d/beat_overlay.cpp" ] && extra="$extra $d/beat_overlay.cpp"
    [ -f "$d/fx_touch.cpp" ] && extra="$extra $d/fx_touch.cpp"
    # With a second thread, like the second core of the board.
    [ -f "$d/render_cores.cpp" ] && extra="$extra $d/render_cores.cpp -DRENDER_TEST_THREAD"
    san=""; [ $v = old ] && san="-fno-sanitize=pointer-overflow"
    c++ $FLAGS $san -Isim/shim -I"$d" sim/pixel_hash.cpp "$d/eye_anim.cpp" \
        "$d/eye_gallery_bundles.cpp" $extra -o "$OUT/$v-$rot"
    "$OUT/$v-$rot" > "$OUT/$v-$rot.txt" &
    pids+=($!)
  done
  for pid in "${pids[@]}"; do wait "$pid"; done  # set -e: stop if one crashed
  # Only eyes that both versions have can be compared.
  only_in() {  # eyes in $1 that are not in $2
    awk 'NR == FNR { known[$1]; next } !($1 in known) { print $1 }' "$2" "$1" | sort -u | wc -l | tr -d ' '
  }
  added=$(only_in "$OUT/new-$rot.txt" "$OUT/old-$rot.txt")
  removed=$(only_in "$OUT/old-$rot.txt" "$OUT/new-$rot.txt")
  [ "$added$removed" = 00 ] || echo "rotate=$rot: not compared: $added added and $removed removed eyes"
  for v in old new; do
    other=old; [ $v = old ] && other=new
    awk 'NR == FNR { known[$1]; next } $1 in known' "$OUT/$other-$rot.txt" "$OUT/$v-$rot.txt" > "$OUT/common-$v.txt"
  done
  mv "$OUT/common-old.txt" "$OUT/old-$rot.txt"
  mv "$OUT/common-new.txt" "$OUT/new-$rot.txt"
  frames=$(wc -l < "$OUT/new-$rot.txt" | tr -d ' ')
  distinct=$(awk '{print $NF}' "$OUT/new-$rot.txt" | sort -u | wc -l | tr -d ' ')
  if [ "$frames" -gt 0 ] && cmp -s "$OUT/old-$rot.txt" "$OUT/new-$rot.txt"; then
    echo "rotate=$rot: $frames frames identical to $REF ($distinct distinct pictures)"
  else
    echo "rotate=$rot: DIFFERENT from $REF, first frames:"
    diff "$OUT/old-$rot.txt" "$OUT/new-$rot.txt" | head -5 || true
    status=1
  fi
done
exit $status
