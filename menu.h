// The hidden settings menu: holding either eye for MENU_HOLD_MS opens it on both. The left
// eye shows the general page, the right one the page for the music. A board without the
// other one can switch between the pages.
#pragma once

#include <stdint.h>

#define MENU_HOLD_MS    3000
#define MENU_TIMEOUT_MS 30000  // closes by itself after the last touch on either eye, without saving

bool menu_visible(void);
void menu_open(void);

/** True while this board shows the page with the home network. */
bool menu_shows_wifi(void);

/** A finger touched the menu at x, y (panel pixels, upright picture). Not while a
 *  frame is sent. */
void menu_tap(int16_t x, int16_t y);

/** Prepare one frame: values, texts, timeout. */
void menu_begin_frame(void);

/** Render one column (top to bottom) or row (left to right) of the panel. */
void menu_render_line(bool column, uint16_t index, uint16_t* out);
