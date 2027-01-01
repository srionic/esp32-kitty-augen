// dance.h -- how the eyes move to the music. Plain C++ without Arduino; stage.cpp feeds it
// and puts the result on the display.
//
//   beat     a small pulse; the 1 of each bar is stronger. The gaze moves on the 1 only, and
//            on all four beats in every fourth bar
//   no kick  calm: a little at first, a lot from 16 beats on. Real eyes look sleepy but never
//            close, everything else gets slower and darker
//   back     wakes up, lights up once and moves strongly for some beats: the more, the longer
//            the kick was missing. After 14 beats or more that is the drop, with all there is.
//            How, is up to every design (FxFrame::hit, drop_s, force). After a fill of less
//            than 7 beats only the pulse goes on
//   bars     what a design does now and then happens on the 1 of a bar, of 2, 4 or 8 bars: it
//            is timed by DancePose::song, a clock that is in step with the count from 1 to 32
//
// Safety (photosensitive epilepsy, see README.md): beats change size, pupil and gaze, never
// the brightness. Only a kick that comes back lights up, and at most once in FLASH_PAUSE_MS. The
// one exception is FX_PING_PONG, with a limit of its own.
#pragma once

#include <stdint.h>

// What both eyes have to know about the music. The left one hears it and tells the right one.
struct DanceCue {
  bool     playing;     // there is a beat. Without one, count, phrase, period_ms and beat_ms only
                        // tell the musical time, so that both eyes have the same
  bool     known;       // the place of the 1 of the phrase is known
  bool     gone;        // the kick is missing
  uint8_t  count;       // 1 .. 32; 0 = nothing known, not even the musical time
  uint8_t  phrase;      // goes up with every phrase
  uint8_t  gone_beats;  // so far, at the start of this beat
  float    period_ms;   // of a beat
  uint32_t beat_ms;     // start of this beat; all times on the shared clock
  uint32_t drop_ms;     // the kick came back,
  uint8_t  drop;        // after so many beats; 0 = not lately
};

// Musical time, for the events of the designs: SONG_BEAT_MS per beat however fast the music is, and
// a phrase of 32 beats begins at every multiple of SONG_PHRASE_MS. So "every 4000 ms" is on the 1
// of every second bar.
static constexpr uint32_t SONG_BEAT_MS   = 500;
static constexpr uint32_t SONG_BAR_MS    = 4 * SONG_BEAT_MS;
static constexpr uint32_t SONG_PHRASE_MS = 8 * SONG_BAR_MS;
static constexpr uint32_t SONG_WRAP_MS   = 256 * SONG_PHRASE_MS;  // DanceCue::phrase counts so far

/** Where the music is at time t of the shared clock, 0 .. SONG_WRAP_MS. cue.count must not be 0. */
uint32_t dance_song_ms(const DanceCue& cue, uint32_t t);
/** The phrase to put into a cue so that the musical time goes on from song without a jump. The place
 *  in the phrase is found by hurrying or waiting. */
uint8_t dance_phrase(const DanceCue& cue, uint32_t t, uint32_t song);

/** For showing the eyes without music: beat, break and drop in a loop of 15 seconds. t: the shared
 *  clock, so both eyes do the same. */
DanceCue dance_demo(uint32_t t);

struct DancePose {
  float follow = 0;       // 0 .. 1: how much gaze and pupil come from here, else from eye_anim
  float x = 0, y = 0;     // gaze, -1 .. 1, right and up
  float droop = 0;        // real eyes look down by so much more
  float pupil = 0.5f;     // 0 .. 1
  float blink = 1;        // lids of the eyes that have some: 1 = open
  bool  may_blink = true; // by themselves; not while calm, nor in a drop
  float lids = 1;         // of real eyes: 1 = open, sleepy about 2/3
  float calm = 0;         // 0 .. 1: slower and darker
  float zoom = 1;         // 1 or more
  float flash = 0;        // 0 .. 1, the light of a drop
  float drop_s = 1e9f;    // seconds since the latest drop, also a small one
  float force = 0;        // 0 .. 1, how much of a drop that is; 1 = after a real break
  float swing = 1, rush = 0;  // for speed()
  float count = -1;       // 0 .. 32: beats since the 1 of the phrase, goes on without a kick; -1 = no music
  float groove = 0;       // 0 .. 1: there is a kick to move to
  uint32_t song = 0;      // musical time, see SONG_BEAT_MS. Never goes backwards. Slower while calm

  /** Speed of the movement of the computed designs. slowest: when it is all calm. */
  float speed(float slowest, float fastest) const {
    const float v = (1 - (1 - slowest) * calm) * swing + rush;
    return v < fastest ? v : fastest;
  }
};

class Dance {
public:
  static constexpr uint32_t FLASH_PAUSE_MS = 5000;
  static constexpr int      SLEEPY_BEATS = 16;  // from here on the eyes get sleepy
  // From here on it is a drop when the kick comes back; the length is sometimes 1 or 2 too short.
  static constexpr int      DROP_BEATS = SLEEPY_BEATS - 2;
  // After a shorter gap it is a small one, from 8 beats on (the same 1 too short). A fill is shorter:
  // it only stops the pulse, or the real drops would wear off.
  static constexpr int      SMALL_DROP_BEATS = 7;

  /** 0 .. 1: how strong the eyes react to a kick that was missing for so many beats. */
  static float force_of(int beats);

  /** Once per frame. t: shared clock. awake: somebody touches the display. */
  const DancePose& update(uint32_t t, const DanceCue& cue, bool awake);

private:
  void follow_song(uint32_t t, const DanceCue& cue, uint32_t passed);

  DancePose pose_;
  float     song_part_ = 0;                // of a millisecond, belongs to pose_.song
  uint32_t  t_ = 0, drop_ms_ = 0, flash_ms_ = 0;
  bool      started_ = false, dropped_ = false, flashed_ = false, lit_ = false;
  float     strength_ = 0;                 // of the kick that came back last
  float     drop_age_ = 1e9f;              // seconds since then
  float     force_ = 0;                    // of the drop that the designs show
  float     push_age_ = 1e9f;              // seconds since then
  float     light_ = 0;                    // how bright it lights up
  float     groove_ = 0, calm_ = 0, sleepy_ = 0;
};
