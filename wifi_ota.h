// Firmware updates over WiFi, always ready while the home network is in range.
// ESP-NOW (eye_sync) and the network share one radio and therefore one channel:
// the router has to use EYE_SYNC_CHANNEL. The board looks for it only there, so
// the pair sync keeps working with and without the network.

#pragma once

/** Call once from setup() after eye_sync_init(). */
void wifi_ota_init(void);

/** Call between two frames. Blocks for the whole transfer during an update. */
void wifi_ota_poll(void);

/** While this is true, packets may leave the board late. */
bool wifi_ota_scanning(void);
