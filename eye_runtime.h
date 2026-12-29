#pragma once

#include <stdint.h>

struct EyeRuntime {
  const char* name;
  uint16_t screen_w, screen_h;
  uint16_t sclera_width, sclera_height;
  uint16_t iris_width, iris_height;
  uint16_t iris_map_width, iris_map_height;
  int16_t iris_min, iris_max;
  uint8_t lid_shade;       // depth of the shadow below the upper lid, 0 = hard edge
  uint8_t lid_drop_min, lid_drop_max;  // lid_curves: gap to the upper curve when looking up / down
  bool full_disc;          // only iris and pupil: lids just blink, pupils in sync
  const uint16_t* sclera;  // nullptr = black
  const uint16_t* iris;
  const uint8_t* upper;
  const uint8_t* lower;
  // Replaces upper/lower if set: [side][upper, lower][screen_w], the height of the
  // lid edges per column of the picture in 1/16 pixels.
  const int16_t* lid_curves;
  const uint16_t* polar;
  // FxId from fx_eyes.h: computed design without baked images. 0 = baked.
  uint8_t fx;
};
