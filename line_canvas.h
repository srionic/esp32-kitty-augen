// Shapes and text without a picture in memory: every shape fills its part of the one line
// that is being rendered. For the menu and other pictures in the resolution of the panel.
#pragma once

#include <stdint.h>

struct LineCanvas {
  bool      column;  // the line is a column (top to bottom), else a row
  int       index;   // which one
  uint16_t* out;     // PANEL_WIDTH pixels

  void clear(void);
  void rect(int x, int y, int w, int h, uint16_t color);
  void disk(int cx, int cy, int r, uint16_t color);
  /** Centered at x; y is the upper edge. A font pixel is scale panel pixels wide. */
  void text(int x, int y, int scale, uint16_t color, const char* s);
};

#define LINE_RGB(r, g, b) ((uint16_t)(((r) >> 3) << 11 | ((g) >> 2) << 5 | (b) >> 3))
