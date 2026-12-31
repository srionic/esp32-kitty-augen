#include "line_canvas.h"

#include <Arduino.h>
#include <string.h>

#include "config.h"
#include "font5x7.h"

void LineCanvas::clear(void) { memset(out, 0, PANEL_WIDTH * sizeof(uint16_t)); }

void LineCanvas::rect(int x, int y, int w, int h, uint16_t color) {
  const int across = column ? x : y, thick = column ? w : h;
  if (index < across || index >= across + thick) return;
  const int from = column ? y : x, to = from + (column ? h : w);
  for (int i = max(from, 0); i < min(to, PANEL_WIDTH); i++) out[i] = color;
}

void LineCanvas::disk(int cx, int cy, int r, uint16_t color) {
  const int d = index - (column ? cx : cy);
  if (abs(d) > r) return;
  const int half = (int)sqrtf((float)(r * r - d * d));
  if (column) rect(index, cy - half, 1, 2 * half + 1, color);
  else rect(cx - half, index, 2 * half + 1, 1, color);
}

void LineCanvas::text(int x, int y, int scale, uint16_t color, const char* s) {
  int left = x - ((int)strlen(s) * 6 - 1) * scale / 2;
  for (; *s; s++, left += 6 * scale) {
    if (*s < ' ' || *s > '~') continue;
    if (column ? (index < left || index >= left + 5 * scale)
               : (index < y || index >= y + 7 * scale)) {
      continue;
    }
    const uint8_t* glyph = kFont5x7[*s - ' '];
    for (int c = 0; c < 5; c++) {
      for (int r = 0; r < 7; r++) {
        if (glyph[c] >> r & 1) rect(left + c * scale, y + r * scale, scale, scale, color);
      }
    }
  }
}
