// Run with make -C sim check-show SAN=1. Exercise both scan directions,
// including the first frame after every change of scratch-buffer owner.
#include <Arduino.h>
#include "eye_gallery.h"
#include "eye_side.h"
#include "fx_eyes.h"

uint8_t g_eye_side;
static uint16_t frame[466][466];

int main() {
  const uint8_t order[] = {FX_PLASMA, FX_DMT, FX_STORM, FX_DRAGON, FX_CHROME};
  for (int j = 0; j < 5; j++) {
    const EyeRuntime& eye = eye_gallery[EYE_GALLERY_NUM - 1 - j];
    const int size = eye.screen_w;
    if (eye.fx != order[j] || size != eye.screen_h ||
        size != (eye.fx == FX_DRAGON ? FX_DRAGON_SIZE : FX_SHOW_SIZE)) return 1;
    for (int side = 0; side < 2; side++) {
      g_eye_side = side;
      for (uint32_t t : {0u, 119u, 240u, 471u, 2369u, 2370u, 4900u, 6300u, 6699u, 0xffffffffu}) {
        const int16_t gaze = (t & 1) ? 1023 : 0;
        const FxFrame f{t, gaze, gaze, 1024, 256, &eye};
        fx_begin_frame(eye.fx, f);
        for (int y = 0; y < size; y++) fx_render_line(false, y, frame[y]);
        fx_begin_frame(eye.fx, f);
        int lit = 0;
        for (int x = size - 1; x >= 0; x--) {
          uint16_t line[466];
          fx_render_line(true, x, line);
          for (int y = 0; y < size; y++) {
            const int dx = 2*x - size + 1, dy = 2*y - size + 1;
            if (dx*dx + dy*dy >= (size-2)*(size-2)) continue;
            if (line[y] != frame[y][x]) {
              fprintf(stderr, "%s t=%u side=%d pixel (%d,%d) differs\n", eye.name, t, side, x, y);
              return 1;
            }
            lit += line[y] != 0;
          }
        }
        if (lit < size) return 1;
      }
    }
    printf("%s %dx%d OK\n", eye.name, size, size);
  }
}
