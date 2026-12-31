// The frame rate without a USB cable: tools/measure_fps.py asks for an eye over the home network
// and gets the lines of render_perf back.
//
// It has no password. In the home network anybody could change the eye with it, but nothing else;
// updates have one (wifi_ota.h). Away from home there is no connection and so nothing to reach.
#pragma once

#include "config.h"

#if WIFI_OTA_ENABLE && defined(ARDUINO_ARCH_ESP32)
/** Call between two frames, while the board is in the network. */
void perf_remote_poll(void);

/** One line for whoever asked in the last minutes. */
void perf_remote_send(const char* line);
#else  // the simulator
inline void perf_remote_poll(void) {}
inline void perf_remote_send(const char*) {}
#endif
