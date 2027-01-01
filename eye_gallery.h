#pragma once

#include "eye_runtime.h"

extern const EyeRuntime eye_gallery[];
extern const unsigned EYE_GALLERY_NUM;

void eye_renderer_set_active(const EyeRuntime* e);

void eye_gallery_init(void);
void eye_gallery_next(void);
void eye_gallery_prev(void);
/** Show `bpm`, on both displays. */
void eye_gallery_show_music(void);
/** Set the active gallery to the given index WITHOUT broadcasting.
 *  Used by the sync receive path to avoid re-triggering a network round trip. */
void eye_gallery_apply_remote_index(uint8_t idx);
void eye_gallery_poll(void);

/** The other display was touched: the time until the next eye starts over. A touch on
 *  this one does the same. */
void eye_gallery_touched(void);

/** millis() of the latest touch on either display, 0 = none yet. */
uint32_t eye_gallery_touch_ms(void);

/** Shows another eye, picked at random, when the time set in the menu is over. Call once per frame. */
void eye_gallery_auto_change(void);

/** CST9217 on the Waveshare AMOLED — call after `display_begin()` (Wire up). */
void eye_gallery_touch_begin(void);

/** Poll touch between animation frames (`split` can block `loop()` for a long time). */
void eye_gallery_poll_touch_during_render(void);

/** Fast check during rendering loop (checks INT pin before polling). */
void eye_gallery_check_fast_touch(void);

