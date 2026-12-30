// Frame rate and slowest frame per interval, and with RENDER_PROFILE 1 the time per frame split by
// phase. A lap charges the time since the previous lap to one phase, so the
// phases always add up to the whole frame.
#pragma once

#include <stdint.h>

#include "config.h"

enum RenderPhase : uint8_t {
  PERF_OTHER,   // animation, sync, lids, address window
  PERF_TOUCH,   // interrupt pin check per source column
  PERF_RENDER,  // drawEyeColumn / drawEyeRow / fx_render_line
  PERF_SCALE,   // enlarging to panel rows in the DMA buffer
  PERF_WAIT,    // CPU idle until a DMA buffer is free
  PERF_QUEUE,   // handing the transfer to the SPI driver
  PERF_PHASES
};

/** Call once per frame. Prints a line every RENDER_PERF_INTERVAL_MS and starts
 *  over when the eye changes, so that a line never mixes two eyes. */
void render_perf_frame(const char* eye_name);

/** What render_perf_frame() gets while the menu covers the eye. */
#define RENDER_PERF_MENU "menu"

/** Latest measured frames per second of an eye (not of the menu), 0 = none yet. */
float render_perf_eye_fps(void);

#if RENDER_PROFILE
void render_perf_lap(RenderPhase phase);
#define PERF_LAP(phase) render_perf_lap(phase)
#else
#define PERF_LAP(phase) ((void)0)
#endif
