// Computed eye designs: spirals, disco ball, lasers, ... No baked images, every
// frame is a function of the clock that both boards share (eye_sync_clock_ms),
// so the two eyes match without sending anything per frame.
#pragma once

#include <stdint.h>

struct EyeRuntime;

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
  FX_GLITCH_ALMOND,
  FX_TRIPPY,
  FX_KITTIES,
};

// Source resolution; the row expander scales it up like the baked eyes.
#define FX_SIZE 240

struct FxFrame {
  uint32_t t;             // shared clock, ms
  int16_t  gazeX, gazeY;  // 0 .. 1023, as in eye_anim_frame_gaze()
  int32_t  pupil;         // 0 (narrow) .. 1024 (wide)
  int32_t  open;          // eyelids: 256 = open, 0 = closed
  const EyeRuntime* eye;  // for designs that use the tables of a baked eye
};

/** Prepare one frame. Call before the lines of that frame. */
void fx_begin_frame(uint8_t fx, const FxFrame& f);

/** True for designs that react to a vertical swipe. */
bool fx_can_spin(uint8_t fx);

/** Spin the design on top of its own movement, slowing down over a few seconds;
 *  FX_TRIPPY and FX_KITTIES swirl and melt instead.
 *  turns: whole turns, > 0 = clockwise on the display that was touched, at most
 *  FX_MAX_TURNS either way. start_ms: shared clock. remote: the other display was
 *  touched. The same push twice counts once. */
#define FX_MAX_TURNS 6
void fx_push(uint32_t start_ms, int turns, bool remote);

/** Render one column (top to bottom) or row (left to right) of FX_SIZE pixels. */
void fx_render_line(bool column, uint16_t index, uint16_t* out);
