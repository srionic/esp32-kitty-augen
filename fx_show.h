// Scratch storage of the paired showcase scenes. Coordinates in display space,
// clockwise from the right. Only the active design occupies internal RAM.
#pragma once
#include "fx_eyes.h"
#include "fx_touch.h"
#include "render_cores.h"

struct Show {
  void begin(uint8_t fx, const FxFrame& f, int side, const FxContacts& fingers, const Hand& hand, bool firstFrame);
  void render(uint8_t fx, bool column, int index, uint16_t* out, int core);

 private:
  static constexpr int N = FX_SHOW_SIZE;
  struct Pt { float x, y; };
  struct Segment { int16_t x, y, u, v; uint16_t light; };  // 1/16 pixel
  struct Electric {
    static constexpr int Grid = N / 4 + 2, Rows = RENDER_STRIP_LINES;
    Segment lines[13 * (2 * 56 + 4 * 17)];  // leaders, wisps and four branches each
    int count;
    int cloudX[N], cloudY[N], sky;
    uint16_t glow[Grid * Grid];
    // Some lines drawn ahead, by each core for itself.
    struct Strip {
      int first;
      uint8_t light[Rows][N];
    } strips[2];
    uint16_t colors[512];
    void arc(Pt p, Pt q, float power);
    struct Stream {
      Pt tip, tail;
      float pull;
    } stream[2];
    uint32_t last;
    void plasma(const FxFrame& f, const FxContacts& fingers);
    // Lightning made by touch.
    struct Strike {
      float age, power;  // seconds, < 0 = still to come; 0 = none
      Pt at;
      uint32_t seed;
    } strike;
    float load;          // 0 .. 1, how much the finger is charged
    float calm;          // 0 .. 1, keeps the storm's own lightning away
    Pt wind;             // where the clouds are pushed to, pixels
    void bolt(Pt from, Pt to, uint32_t seed, float grown, float power, float spread, bool branches);
    void storm(const FxFrame& f, int side, const Hand& hand);
    void diffuse();
    void paint(Strip& strip, bool column) const;
    void render(bool column, int index, uint16_t* out, int core);
  };
  struct Tunnel {
    int cx, cy;
    static constexpr int Radii = 384, Rim = 64;
    int16_t twist[Radii], depth[Radii], warp[1024];
    uint8_t blur[Radii], shade[Rim];
    uint16_t gold[Rim][64];
    bool lens, blaze;
    uint16_t light[Radii];  // of a drop, by the distance from the middle
    struct Motion { float pull, speed, travel; };
    Motion start;
    bool held;
    uint32_t since, last;
    float aimX, aimY;
    Motion at(uint32_t t) const;
    void begin(const FxFrame& f, const FxContacts& fingers);
    void render(bool column, int index, uint16_t* out);
  };
  struct Dragon {
    static constexpr int Size = FX_DRAGON_SIZE;
    int16_t pupil[Size], tex[Size], heat[Size], lid[Size];
    static constexpr int Hottest = 512 + 376;  // with the fire of a drop
    uint16_t colors[Hottest];
    int last;  // of the colors in use
    int cx, cy, dx, dy;
    // While it is touched, the whole iris spreads out from the finger, and the tables have
    // room for the parts that this brings into view: index = distance to the slit + Size.
    bool touched;
    int16_t wide[2 * Size], column[2 * Size], glow[2 * Size];
    Spread::Node node[Spread::nodes(Size) * Spread::nodes(Size)];
    uint32_t blinkStart;
    bool blinking;
    float lidOpening(const FxFrame& f);
    void begin(const FxFrame& f, int side, const Hand& hand);
    uint32_t iris(int u, int v) const;
    void renderTouched(bool column, int index, uint16_t* out);
    void render(bool column, int index, uint16_t* out);
  };
  struct Chrome {
    struct Normal { int16_t x, y, d; };
    static constexpr int Grid = N / 4 + 1;
    Normal field[Grid * Grid];
    Fluid fluid;
    Pt off[12], speed[12];  // how far the drops are from where they would be
    void begin(const FxFrame& f, const Hand& hand, const FxContacts& fingers);
    void render(bool column, int index, uint16_t* out);
  };
  union {
    Chrome chrome;
    Dragon dragon;
    Tunnel tunnel;
    Electric electric;
  };
  int mirror;
};
