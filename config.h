// v2a config for Waveshare ESP32-S3-Touch-AMOLED-1.75 (CO5300 QSPI, 466x466).
// Full-panel render: the 240-baked default_large asset is stretched NN to
// the full 466x466 panel in drawEye() via Bresenham source mapping.
// See docs/superpowers/specs/2026-04-18-v2a-full-panel-render-design.md.

#pragma once

// Source-space constants (SCREEN_WIDTH/HEIGHT, SCLERA_*, IRIS_*, IRIS_MAP_*)
// come from the asset header.
#include "data/default_large.h"

// Which eye this board renders. Affects eyelid mirror direction and the
// small X-convergence offset that makes a pair look fixated.
#define EYE_SIDE_LEFT  0
#define EYE_SIDE_RIGHT 1
#define EYE_SIDE       EYE_SIDE_LEFT

// Physical panel = render target. v2a fills it completely.
#define PANEL_WIDTH   466
#define PANEL_HEIGHT  466
#define RENDER_WIDTH  PANEL_WIDTH
#define RENDER_HEIGHT PANEL_HEIGHT

// v2a assumes the asset is no larger than the panel in either axis.
// (Downscale would still be correct math but is out of scope.)
static_assert(SCREEN_WIDTH  <= RENDER_WIDTH,
              "v2a renderer assumes SCREEN_WIDTH <= RENDER_WIDTH");
static_assert(SCREEN_HEIGHT <= RENDER_HEIGHT,
              "v2a renderer assumes SCREEN_HEIGHT <= RENDER_HEIGHT");

// AMOLED brightness (0..255). Sent to CO5300 via command 0x51.
#define DISPLAY_BRIGHTNESS 200

// Behavior flags (retained from v1).
#define TRACKING      // upper lid tracks the pupil
#define AUTOBLINK     // random blinks on top of any manual blink triggers
#define IRIS_SMOOTH   // low-pass the iris scale input

// Iris range defaults -- may be overridden by the eye asset header above.
#if !defined(IRIS_MIN)
  #define IRIS_MIN  90
#endif
#if !defined(IRIS_MAX)
  #define IRIS_MAX  130
#endif
