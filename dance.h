// dance.h -- how the eyes move to the music. Plain C++ without Arduino; stage.cpp feeds it
// and puts the result on the display.
//
//   beat     a small pulse; the 1 of each bar is stronger. The gaze moves on the 1 only, and
//            on all four beats in every fourth bar
//   no kick  calm: a little at first, sleepy from 16 beats on. The eyes never close
//   back     wakes up; after 16 beats or more that is the drop: the eye tears open, lights up
//            once and moves strongly for some beats
//
// Safety (photosensitive epilepsy, see README.md): beats change size, pupil and gaze, never
// the brightness. Only a drop lights up, and at most once in FLASH_PAUSE_MS.
#pragma once

#include <stdint.h>

// What both eyes have to know about the music. The left one hears it and tells the right one.
struct DanceCue {
  bool     playing;     // there is a beat
  bool     known;       // the place of the 1 of the phrase is known
  bool     gone;        // the kick is missing
  uint8_t  count;       // 1 .. 32
  uint8_t  phrase;      // goes up with every phrase
  uint8_t  gone_beats;  // so far, at the start of this beat
  float    period_ms;   // of a beat
  uint32_t beat_ms;     // start of this beat; all times on the shared clock
  uint32_t drop_ms;     // the kick came back,
  uint8_t  drop;        // after so many beats; 0 = not lately
};

struct DancePose {
  float follow = 0;       // 0 .. 1: how much gaze and pupil come from here, else from eye_anim
  float x = 0, y = 0;     // gaze, -1 .. 1, right and up
  float pupil = 0.5f;     // 0 .. 1
  float blink = 1;        // lids of the eyes that have some: 1 = open
  bool  may_blink = true; // by themselves; not while calm, nor in a drop
  float lids = 1;         // lids of all: 1 = open, sleepy about 2/3
  float light = 1;        // brightness, falls slowly while calm
  float zoom = 1;         // 1 or more
  float flash = 0;        // 0 .. 1, lights up from the middle
  float wave = -1;        // radius of the ring of light, 1 = edge of the glass; < 0: none
  float speed = 1;        // of the movement of the computed designs
};

class Dance {
public:
  static constexpr uint32_t FLASH_PAUSE_MS = 5000;
  static constexpr int      SLEEPY_BEATS = 16;  // from here on the eyes get sleepy

  /** Once per frame. t: shared clock. awake: somebody touches the display. */
  const DancePose& update(uint32_t t, const DanceCue& cue, bool awake);

private:
  DancePose pose_;
  uint32_t  t_ = 0, drop_ms_ = 0, flash_ms_ = 0;
  bool      started_ = false, dropped_ = false, flashed_ = false;
  float     strength_ = 0;                 // of the latest drop
  float     drop_age_ = 1e9f;              // seconds since then
  float     groove_ = 0, calm_ = 0, sleepy_ = 0;
};
