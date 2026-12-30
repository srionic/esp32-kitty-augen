// Firmware updates over WiFi, always ready while the home network is in range.
// ESP-NOW (eye_sync) and the network share one radio and therefore one channel:
// the router has to use the channel from the settings. The board connects only there,
// so the pair sync keeps working with and without the network. While the menu is open
// it also looks on the other channels, to show where the network is.

#pragma once

#include <stdint.h>

enum class WifiNet : uint8_t {
  OFF,         // no updates over WiFi in this firmware
  SEARCHING,   // not known yet
  NOT_FOUND,
  ELSEWHERE,   // on another channel
  CONNECTING,
  FAILED,      // on our channel, but no connection
  CONNECTED
};

struct WifiStatus {
  WifiNet net;
  int     rssi;     // dBm, unless OFF, SEARCHING or NOT_FOUND
  uint8_t channel;  // of the network, as rssi
};

/** Call once from setup() after eye_sync_init(). */
void wifi_ota_init(void);

/** Call between two frames. Blocks for the whole transfer during an update. */
void wifi_ota_poll(void);

/** While this is true, packets may leave the board late. */
bool wifi_ota_scanning(void);

/** Leaves the network because the channel changes; then searches again. */
void wifi_ota_leave(void);

WifiStatus wifi_ota_status(void);
