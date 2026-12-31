// Listens to the music with the two microphones of the board, in the background on the core
// that also runs WiFi. Every board hears for itself.
#pragma once

#include <stdint.h>

#include "beat_detector.h"
#include "song_structure.h"

struct MusicState {
  const char* error;       // nullptr = the microphones work
  BeatOutput  beat;        // tempo, beat, bands
  SongOutput  song;        // is the kick there, count 1..32
  uint32_t    beats;       // counters, so that a slow picture misses none
  uint32_t    kicks;
  uint32_t    count_ms;    // millis() when song.count got its value
  uint32_t    phrases;     // so many times the count was at 1
  uint32_t    back_ms;     // millis() when the kick came back, 0 = not yet
  int         back_after;  // and after how many beats
  uint32_t    clip_ms;     // millis() when it was last too loud, 0 = never
  float       level_db[2]; // of both microphones, dB full scale
  float       peak_db;
  float       gain;        // of the microphones, dB
};

/** Starts the microphones. Call after display_begin() (Wire up). Without them everything
 *  else keeps working. */
void music_begin(void);

/** Sets the gain. Call once per frame, on the core that also talks to the touch chip. */
void music_tick(void);

/** Stops listening and frees internal RAM for a WiFi update, or starts again. */
void music_pause(bool pause);

/** What was heard until now. */
void music_get(MusicState* out);
