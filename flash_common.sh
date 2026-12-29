# shellcheck shell=bash disable=SC2034
# Shared by the flash scripts; source it from the repo root.

# Two app partitions of 3 MB each: an update over WiFi goes into the unused one.
FQBN="esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc,FlashMode=qio,FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB"

secrets_filled() {
  [ -f "$1" ] && ! grep -qE '^#define .*"(YOUR_WIFI_NAME|YOUR_WIFI_PASSWORD|CHOOSE_ANY_PASSWORD)"' "$1"
}

# Git does not carry wifi_secrets.h into other worktrees, so take it from one that has it.
find_secrets() {
  secrets_filled wifi_secrets.h && return 0
  local dir
  while IFS= read -r dir; do
    if secrets_filled "$dir/wifi_secrets.h"; then
      cp -p "$dir/wifi_secrets.h" wifi_secrets.h
      echo "Copied wifi_secrets.h from $dir"
      return 0
    fi
  done < <(git worktree list --porcelain 2>/dev/null | sed -n 's/^worktree //p')
  return 1
}

# arduino-cli wants the folder to be named like the .ino, which worktrees are not.
SKETCH=build/esp32-kitty-augen
stage_sketch() {
  mkdir -p "$SKETCH"
  rsync -a --delete --delete-excluded --include='/data/***' --include='/generated/***' \
    --include='/*.ino' --include='/*.h' --include='/*.cpp' --exclude='*' ./ "$SKETCH/"
}
