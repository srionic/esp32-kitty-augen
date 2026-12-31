// beat_detector.h -- kick and tempo detection for techno, 100 to 140 BPM.
//
// Plain C++ without Arduino, so that the same code runs on the board (mic_test.ino)
// and on the desktop against synthetic and recorded music (mic_test.py).
//
// Two outputs with different strengths:
//   kick   heard just now, a few hops late. Nothing is guessed, but bass notes can
//          trigger it and quiet kicks are missed.
//   beat   the steady grid of the tempo. Predicted, so it comes without delay, and it
//          goes on for a while when the kick pauses. Needs a few seconds to lock.

#pragma once

#include <stdint.h>

#define BEAT_SAMPLE_RATE 16000
#define BEAT_HOP         128      // samples per call: 8 ms
#define BEAT_HOPS_PER_S  ((float)BEAT_SAMPLE_RATE / BEAT_HOP)
#define BEAT_HISTORY     1024     // hops the tempo is measured over: 8.2 s

// The search goes a little beyond 100 to 140 so that the edges are found reliably.
// It has to stay below one octave, otherwise half and double tempo become candidates.
#define BEAT_BPM_MIN     92.0f
#define BEAT_BPM_MAX     152.0f

enum BeatBand { BAND_LOW, BAND_LOWMID, BAND_MID, BAND_HIGH, BAND_COUNT };

struct BeatOutput {
  bool  kick;               // a kick was heard in this hop
  float kick_strength;      // its onset strength
  bool  beat;               // the grid has a beat in this hop
  bool  locked;             // the grid is valid
  float bpm;                // 0 while not locked
  float confidence;         // 0..1, how regular the music is
  float phase;              // 0..1 within the beat, 0 = on the beat
  float onset;              // onset strength of this hop, for tuning
  float level_db[BAND_COUNT];   // dB full scale at 0 dB microphone gain
  float level[BAND_COUNT];      // 0..1 relative to the last seconds, for the designs
};

class BeatDetector {
public:
  BeatDetector() { reset(); }
  void reset();

  /** The music is off: whatever comes next has another tempo. Otherwise the old one goes on
   *  for 15 s and more. Keeps the levels, so that the noise of the room does not look loud. */
  void forget_tempo();

  /** One hop of mono samples (-1..1). gain_db is the microphone gain they were
   *  recorded with: a change of the gain must not look like a change of the music. */
  const BeatOutput &process(const float *samples, float gain_db);

private:
  struct Biquad {
    float b0, b1, b2, a1, a2, z1, z2;
    void  lowpass(float hz, float q);
    void  highpass(float hz, float q);
    float run(float x);
  };

  void  measure_bands(const float *samples, float gain_db);
  float band_rise(int band) const;
  float bass_onset(float mid);
  void  detect_kick();
  float tempo_score(float period) const;
  void  start_tempo();
  void  correlate(int lags);
  void  update_tempo();
  void  start_grid();
  void  update_grid();
  float history_at(float hops_ago) const;
  float grid_score(float ago) const;
  float place_score(int place) const;

  Biquad   filters_[BAND_COUNT][3];
  float    energy_[BAND_COUNT][3];      // last hops, for a short average
  float    recent_db_[BAND_COUNT][5];   // last averages, newest first
  float    top_db_[BAND_COUNT];         // slowly falling maximum

  float    tempo_history_[BEAT_HISTORY];   // onset strength, all bands, ring buffer
  float    grid_history_[BEAT_HISTORY];    // the same, only the bass
  uint32_t hops_;
  float    onset_top_;
  float    recent_mid_[3];
  static const int PLACES = 24;
  float    places_[PLACES];             // bass onsets by place in the beat, 0 = on the grid
  uint32_t last_kick_;

  static const int FIRST_LAG = (int)(60 * BEAT_HOPS_PER_S / BEAT_BPM_MAX) - 1;
  static const int LAGS = (int)(BEAT_HOPS_PER_S * 60 / BEAT_BPM_MIN * 4) + 3;
  float    recent_onsets_[BEAT_HISTORY];   // copy of tempo_history_ for the running update
  int      tempo_hops_;                    // hops in it, 0 = no update running
  int      next_lag_;
  float    power_;
  float    autocorr_[LAGS];
  float    period_;                     // hops per beat, 0 = unknown
  float    next_beat_;                  // hops from now
  float    candidate_;
  int      candidate_count_;
  int      weak_count_;

  BeatOutput out_;
};
