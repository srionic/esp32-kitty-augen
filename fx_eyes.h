// Computed eye designs: spirals, disco ball, lasers, ... No baked images, every
// frame is a function of the clock that both boards share (eye_sync_clock_ms),
// so the two eyes match without sending anything per frame.
#pragma once

#include <stdint.h>

struct EyeRuntime;

enum FxId : uint8_t {
  FX_NONE = 0,  // baked eye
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
  FX_DISCO_GRIN,
  FX_CAT_TUNNEL,
  FX_KITTIES,
  FX_EQUALIZER,
  FX_VORTEX,
  FX_HORIZON,
  FX_PING_PONG,
  FX_SCOPE,
  FX_AURORA,
  FX_PLASMA,
  FX_DMT,
  FX_STORM,
  FX_DRAGON,
  FX_CHROME,
  FX_MUSIC,
};

// Standard source resolution; the row expander scales it up like the baked eyes.
#define FX_SIZE 240
#define FX_AURORA_SIZE 466
#define FX_SHOW_SIZE 320
#define FX_DRAGON_SIZE 466
#define FX_MUSIC_SIZE 466

struct FxFrame {
  uint32_t t;             // stage_clock_ms(); what repeats after 500, 1000 or 2000 ms is on the
                          // beat. For what happens every 8 beats or more, take song
  int16_t  gazeX, gazeY;  // 0 .. 1023, as in eye_anim_frame_gaze()
  int32_t  pupil;         // 0 (narrow) .. 1024 (wide)
  int32_t  open;          // eyelids: 256 = open, 0 = closed
  const EyeRuntime* eye;  // for designs that use the tables of a baked eye
  bool     column = false;  // the lines will be columns, see fx_render_line()
  // From the music, see dance.h.
  uint32_t real = 0;       // shared clock, ms: goes on while t is slow
  float    calm = 0;       // 0 .. 1: no kick for long
  float    hit = 0;        // 0 .. 1: light of a drop
  float    drop_s = 1e9f;  // seconds since the drop
  uint32_t song = 0;       // musical time: 500 ms per beat, a phrase of 32 beats begins every 16 s
  float    force = 1;      // 0 .. 1: how much of a drop it is; less than 1 after a short gap
  float    count = -1;     // 0 .. 32: beats since the 1 of the phrase; -1 = no music
  float    groove = 0;     // 0 .. 1: there is a kick to move to
  float    level[4] = {};  // bass to highs, 0 .. 1, see stage_levels()
};

/** Prepare one frame. Call before the lines of that frame. */
void fx_begin_frame(uint8_t fx, const FxFrame& f);

// Coordinates in the unmirrored scene, 0..255 from left/top to right/bottom.
struct FxContacts {
  uint8_t count;
  struct { uint8_t x, y; } point[2];
  uint32_t changed = 0;  // press or release on the shared clock, ms
};
/** True for designs that react to where the fingers are. The baked eyes (FX_NONE) look at them. */
inline bool fx_tracks_fingers(uint8_t fx) {
  return fx == FX_NONE || fx == FX_GLITCH_ALMOND || fx == FX_PLASMA || fx == FX_DMT || fx == FX_STORM || fx == FX_DRAGON ||
         fx == FX_CHROME || fx == FX_ACID || fx == FX_HYPNO || fx == FX_KALEIDO || fx == FX_DISCO ||
         fx == FX_TUNNEL || fx == FX_SYMBOLS;
}
void fx_set_contacts(uint8_t fx, const FxContacts& fingers, bool remote, uint32_t t);

/** How a baked eye reacts to the fingers. Call once per frame. t: stage_clock_ms(), real: the
 *  shared clock. */
struct FxGaze {
  bool  active;  // false: nothing to do
  float weight;  // 0 = its own gaze .. 1 = looks where the finger is
  float x, y;    // there, on this display; the rim is 1, y points down
  float pupil;   // -1 = slit .. 1 = wide open, 0 = as it is
  int   open;    // eyelids: 256 = open, 0 = closed
};
FxGaze fx_gaze(uint32_t t, uint32_t real);

/** True for designs that can be turned by touch like a record, or stirred (FX_TRIPPY). */
bool fx_can_spin(uint8_t fx);

// Turning by touch. The finger holds the picture and moves it; letting go leaves it with
// the speed it had, then it slows down and finds back to its own movement.
// Angles in turns, clockwise on the display that is touched; times on the shared clock.
struct FxSpin {
  uint32_t t;      // time of `angle`
  float    angle;
  float    speed;  // turns per second
  bool     held;
};

void fx_spin_grab(uint32_t t);                // stops the picture as it is now
void fx_spin_move(uint32_t t, float turns);   // also call it when the finger rests
void fx_spin_release(uint32_t t, bool stop);  // stop: without momentum
/** What the other display needs to follow (false: nothing), and what it does with it. */
bool fx_spin_state(FxSpin* out);
void fx_spin_follow(const FxSpin& other);

/** How many neighbouring lines one core should render, see render_lines_begin(). More than 1
 *  for designs that draw a strip ahead; other blocks give the same picture, but slower. */
uint32_t fx_block_lines(uint8_t fx);

/** Render one column (top to bottom) or row (left to right) of screen_w pixels. Both cores
 *  may do so at the same time, each with its own number (0 or 1). */
void fx_render_line(bool column, uint16_t index, uint16_t* out, int core = 0);
