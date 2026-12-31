// What the fingers do to a design, for all designs that react to where they are.
//
// Both boards work this out from the same contacts, each for itself. So nothing may stay:
// everything finds back to 0 after the finger is gone, and then the displays agree again.
#pragma once

#include "fx_eyes.h"

struct Hand {
  // Scene coordinates: the middle is 0, the rim 1, y points down. x is mirrored on the
  // left eye, so that a finger next to the nose is at x < 0 on both.
  float x, y;         // glides to the finger, or to the middle between two
  float fromX, fromY; // the same in the frame before
  float vx, vy;       // its speed, per second; fades after lifting
  float pull;         // 0 .. 1, rises while touched and falls afterwards
  float jelly;        // the same as a spring: swings to both sides of 0 after lifting
  float charge;       // 0 .. 1, how long the finger has been resting; full after 1.5 s
  float burst;        // the charge when it was lifted; fades
  float wind;         // turns around the middle, clockwise in the scene; keeps its momentum,
                      // then unwinds to 0
  float coil;         // the same as a spring
  float zoom;         // two fingers: how far apart since they came, log2
  float bliss;        // 0 .. 1, how much it is being stroked
  float dt;           // seconds since the frame before
  float edge;         // seconds since the finger came or was lifted
  float ring;         // seconds since a ring started: when it came, or was lifted after resting
  float ringPower;    // 1, or up to 1.6 after resting; it is up to the design to let it fade
  bool  down, came, left;  // came, left: in this frame
  bool  fresh;        // all of it starts over: another design, or the clock was set
  bool  remote;       // on the other display
  bool  active;       // false: everything is 0, draw as if there was no touch

  bool tapped() const { return left && lasted < 0.35f && way < 0.25f; }
  void update(uint8_t fx, const FxContacts& fingers, bool other, uint32_t t);

 private:
  int      count;
  float    apart, slope;   // of two fingers
  float    spin, rub, way, lasted;
  float    jellySpeed, coilSpeed;
  uint32_t last;
  uint8_t  owner;
  bool     used;
};

// A thin layer of liquid. The finger drags it along, it flows around and forms vortices,
// and slowly everything returns to where it was.
struct Fluid {
  static constexpr int N = 24;  // cells across the glass, with a wall around
  bool  moving;                 // false: at rest, all offsets are 0
  float u[N * N], v[N * N];     // speed, cells per second
  float dx[N * N], dy[N * N];   // where the liquid at this place comes from, in cells

  void reset();
  void step(const Hand& hand);
  // At gx, gy (cells, 0 .. N - 1).
  static float at(const float* f, float gx, float gy);

 private:
  float p[N * N], a[N * N], b[N * N];
  void  push(const Hand& hand);
  void  carry(float* f, float* g, float dt);
  void  settle();
};
