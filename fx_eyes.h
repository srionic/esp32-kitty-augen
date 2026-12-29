// Computed eye designs: spirals, disco ball, lasers, ... No baked images, every
// frame is a function of the clock that both boards share (eye_sync_clock_ms),
// so the two eyes match without sending anything per frame.
#pragma once

#include <stdint.h>

enum FxId : uint8_t {
  FX_NONE = 0,  // baked eye
  FX_GLITCH,
  FX_DISCO,
  FX_LASER,
  FX_TUNNEL,
  FX_HYPNO,
  FX_GRIN,
  FX_SYMBOLS,
  FX_KALEIDO,
  FX_VINYL,
  FX_ACID,
  FX_STICKER,
  FX_STICKER_BLACK,
};

// Source resolution; the row expander scales it up like the baked eyes.
#define FX_SIZE 240

struct FxFrame {
  uint32_t t;             // shared clock, ms
  int16_t  gazeX, gazeY;  // 0 .. 1023, as in eye_anim_frame_gaze()
  int32_t  pupil;         // 0 (narrow) .. 1024 (wide)
  int32_t  open;          // eyelids: 256 = open, 0 = closed
};

/** Prepare one frame. Call before the lines of that frame. */
void fx_begin_frame(uint8_t fx, const FxFrame& f);

/** Render one column (top to bottom) or row (left to right) of FX_SIZE pixels. */
void fx_render_line(bool column, uint16_t index, uint16_t* out);
