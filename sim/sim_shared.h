// Shared memory between the simulator window (main.cpp) and one virtual board
// process (board.cpp). Zero-filled memory is a valid "powered off" state.
#pragma once

#include <atomic>
#include <stdint.h>

#include "config.h"

struct BoardShm {
  // Panel RAM in panel-native orientation, host-endian RGB565, double buffered.
  uint16_t              fb[2][PANEL_WIDTH * PANEL_HEIGHT];
  std::atomic<uint32_t> front;       // index of the finished buffer
  std::atomic<uint32_t> frames;      // completed frames since reset
  std::atomic<uint32_t> brightness;  // 0..255, as sent to the CO5300

  // Touch in panel-native coordinates, i.e. what the CST9217 driver returns.
  std::atomic<bool>    touch_down;
  std::atomic<int32_t> touch_x, touch_y;
  std::atomic<bool>    second_down;  // another finger, opposite the first one

  // Pending bytes for Serial.read().
  std::atomic<uint32_t> serial_head, serial_tail;
  char                  serial_buf[64];
};

// Settings memory of a board, see shim/Preferences.h.
struct NvsShm {
  struct { char key[16]; uint32_t value; } entry[8];
};

struct SimShm {
  BoardShm              board[2];   // indexed by EYE_SIDE_LEFT / EYE_SIDE_RIGHT
  NvsShm                nvs[2];
  std::atomic<uint32_t> router;     // channel of the simulated home network, 0 = none
  std::atomic<uint32_t> frame_us;   // simulated panel transfer time, 0 = uncapped
  std::atomic<uint32_t> music_skips;  // see sim_music_skips()
  std::atomic<uint32_t> music_kick;   // see sim_music_kick()
  std::atomic<uint32_t> music_drops, music_breaks;  // see sim_music_drops()
  std::atomic<bool>     link_down;  // true = ESP-NOW packets are lost
};

// Entry point of a virtual board process. Never returns.
[[noreturn]] void board_run(int side, SimShm* shm, int radio_fd);
