// Two sheets of light. All the working storage lives in the FX scratch union.
#pragma once
#include "fx_eyes.h"

struct Aurora {
  void begin(uint32_t t, int side, float turns, const int16_t (&sine)[1024]);
  void render(bool column, int index, uint16_t* out);

 private:
  static constexpr int N = FX_AURORA_SIZE;
  static constexpr int Steps = 192, Rows = 24, Grid = N / 8 + 2;
  struct Point { int16_t x, y; };  // 1/64 pixel
  struct Section {
    Point a, b;  // opposite edges of one sheet
    int light;
  };
  struct Star { Point p; uint8_t light, size; };

  Section sheet[2][Steps + 1];
  Star stars[320];
  uint16_t glow[2][Grid * Grid];
  uint16_t palette[64][64];
  uint8_t strip[2][Rows][N];
  int first;

  void paint(int layer);
  void line(Point a, Point b, int light, int layer);
};
