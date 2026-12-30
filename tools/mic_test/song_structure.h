// song_structure.h -- breaks, drops and a beat counter from 1 to 32.
//
// Sits on top of BeatDetector and hears only the past, like the eyes will. Plain C++
// without Arduino, so that mic_test.py can measure it against labelled tracks.
//
//   break   the kick has gone and stays away for some beats
//   drop    the kick is back after a break of at least five bars
//   count   place in the phrase of 32 beats (8 bars) that nearly all techno is built from.
//           1 is where kicks, basses and hi-hats come and go. Learned from those changes,
//           so it takes until the second or third of them; `count_known` tells.

#pragma once

#include "beat_detector.h"

struct SongOutput {
  bool  beat;           // a new beat: count has changed
  int   count;          // 1..32, 0 = no music yet
  bool  count_known;    // false: runs, but nothing has confirmed where the 1 is
  bool  break_start;    // in this hop
  bool  drop;           // in this hop
  bool  in_break;
  int   break_beats;    // length of the break so far, 0 outside
  float kick_level;     // 0..about 1: strength of the last kick compared with the usual one
};

struct SongTuning {
  float kick_gone      = 0.62f;  // of the usual strength: weaker is no kick
  float kick_back      = 0.68f;
  float break_after    = 6;      // beats without a kick
  float break_after_1  = 2;      // the same from the 1 of a phrase on
  float fill_from      = 16;     // a kick that stops this far into the phrase is a fill at first
  float drop_min_break = 20;     // beats; after a shorter gap the kick is just back
  float drop_confirm   = 2;      // kicks before a drop off the 8-beat grid counts
  float drop_strong    = 0.9f;   // of the usual strength: such a kick needs no second one
  float place_memory   = 256;    // beats
  float drop_weight    = 40;     // of a drop as a hint for the 1, in dB of level change
  float band_max       = 12;     // dB of change that count per band
  float change_min     = 6;      // dB, summed over the bands; less is no hint
  float change_max     = 24;
  float move_score     = 15;     // hints another place needs before the 1 may move there
  float move_ratio     = 1.4f;   // and that many times those of the present 1
  float move_ratio_known = 1.05f;    // the same once the 1 has been known,
  float move_after_known = 4;        // and for so many beats in a row
  float known_score    = 20;
  float known_ratio    = 1.4f;   // best place against the best other one
};

class SongStructure {
public:
  SongTuning tuning;
  SongStructure() { reset(); }
  void reset();

  /** Call after every BeatDetector::process() with its result. */
  const SongOutput &process(const BeatOutput &in);

private:
  static const int HOPS  = 128;       // ring buffer: 1.45 beats at the slowest tempo
  static const int BEATS = 32;        // the same per beat
  void follow(const BeatOutput &in);
  void judge_beat();
  void judge_change();
  void hint(long beat, float weight);
  void place_grid();

  float    low_[5];                   // bass amplitude, newest first
  float    rise_[HOPS];
  float    power_[HOPS][BAND_COUNT];
  uint32_t hops_;
  float    period_;                   // hops per beat, 0 = no music yet
  float    clock_;                    // 0..1 within the beat
  int      other_tempo_, other_place_;    // beats in a row on which the detector disagreed
  bool     judged_;                   // the last beat has been looked at
  long     beat_;                     // number of the beat, -1 = none yet
  float    kick_[BEATS], db_[BEATS][BAND_COUNT];
  float    usual_;                    // usual kick strength
  int      gone_, back_, played_;     // beats in a row without / with kick, kicks so far
  long     gone_since_;
  float    places_[32];               // hints for the 1 by beat number modulo 32
  int      one_;                      // place of the 1
  int      move_wait_;                // beats for which another place has been better
  bool     was_known_;                // the count has been known with this 1
  SongOutput out_;
};
