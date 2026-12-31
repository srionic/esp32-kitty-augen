#include "music.h"

#include <Arduino.h>

#include "config.h"

#if MUSIC_ENABLE && defined(ESP_PLATFORM)
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>

#include <esp_heap_caps.h>
#include <new>

#include "es7210.h"

// In the external RAM, like the stack of the task: of the internal one hardly 20 KB are left,
// and WiFi needs some of them.
struct Ears {
  BeatDetector  detector;
  SongStructure song;
  int16_t       frames[BEAT_HOP][2];
  float         mono[BEAT_HOP];
};
static Ears* s_ears = nullptr;

static portMUX_TYPE   s_lock  = portMUX_INITIALIZER_UNLOCKED;
static MusicState     s_state = {"starting"};
static TaskHandle_t   s_task  = nullptr;
static volatile bool  s_pause = false, s_paused = false;
static volatile float s_wanted_gain = ES7210_GAIN_FULL_BASS;
static volatile float s_gain        = ES7210_GAIN_FULL_BASS;

static float db_of(float amplitude) { return 20 * log10f(amplitude + 1e-6f); }

// Down at once when it clips, up slowly. Only up to where the bass suffers.
static float next_gain(float gain, float peak_db) {
  static uint32_t since_change = 0, quiet = 0;
  since_change++;
  quiet = peak_db < -18 ? quiet + 1 : 0;
  if (peak_db > -1 && since_change > BEAT_HOPS_PER_S / 4 && gain > 0) {
    since_change = 0;
    return gain - 3;
  }
  if (quiet > 8 * BEAT_HOPS_PER_S && gain < ES7210_GAIN_FULL_BASS) {
    quiet = since_change = 0;
    return gain + 3;
  }
  return gain;
}

static void listen(void*) {
  Ears& ears     = *s_ears;
  auto& frames   = ears.frames;
  float square[2] = {0, 0}, peak_db = -120;

  for (;;) {
    if (s_pause) {
      es7210_end();
      s_paused = true;
      while (s_pause) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      s_paused = false;
    }
    if (!es7210_read(frames, BEAT_HOP)) {
      portENTER_CRITICAL(&s_lock);
      s_state.error = "no sound from the ES7210";
      portEXIT_CRITICAL(&s_lock);
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    const uint32_t start   = micros();
    int            highest = 0;
    float          sum[2]  = {0, 0};
    for (int i = 0; i < BEAT_HOP; i++) {
      const int a = frames[i][0], b = frames[i][1];
      highest = max(highest, max(abs(a), abs(b)));
      sum[0] += (float)a * a;
      sum[1] += (float)b * b;
      ears.mono[i] = (a + b) * (0.5f / 32768);
    }
    for (int c = 0; c < 2; c++) {
      square[c] += (sum[c] / BEAT_HOP / (32768.0f * 32768.0f) - square[c]) * 0.03f;
    }
    const float      now_db = db_of(highest / 32768.0f);
    const float      gain   = s_gain;
    const BeatOutput& beat  = ears.detector.process(ears.mono, gain);
    const SongOutput& part  = ears.song.process(beat);
    if (part.stopped) ears.detector.forget_tempo();
    peak_db = max(now_db, peak_db - 0.15f);
    const float level_db[2] = {db_of(sqrtf(square[0])), db_of(sqrtf(square[1]))};
    const uint32_t ms = millis();

    portENTER_CRITICAL(&s_lock);
    s_state.error = nullptr;
    s_state.beat  = beat;
    s_state.song  = part;
    s_state.beats += beat.beat;
    s_state.kicks += beat.kick;
    if (part.beat) {
      s_state.count_ms = ms;
      s_state.phrases += part.count == 1;
    }
    if (part.back) {
      s_state.back_ms    = ms;
      s_state.back_after = part.gone_beats;
    }
    if (highest >= 32700) s_state.clip_ms = ms;
    s_state.level_db[0] = level_db[0];
    s_state.level_db[1] = level_db[1];
    s_state.peak_db     = peak_db;
    s_state.gain        = gain;
    portEXIT_CRITICAL(&s_lock);

    if (s_wanted_gain == gain) s_wanted_gain = next_gain(gain, now_db);
#if RENDER_PROFILE
    static uint32_t hops = 0, busy = 0, slowest = 0;
    const uint32_t took = micros() - start;
    busy += took;
    slowest = max(slowest, took);
    if (++hops == 5 * (uint32_t)BEAT_HOPS_PER_S) {
      Serial.printf("music: %.1f%% of a core, slowest %u us, %u lost, stack %u, internal RAM %u (lowest %u, block %u)\n",
                    busy / 50000.0f, (unsigned)slowest, (unsigned)es7210_overruns(),
                    (unsigned)uxTaskGetStackHighWaterMark(nullptr),
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                    (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
      hops = busy = slowest = 0;
    }
#else
    (void)start;
#endif
  }
}

void music_begin(void) {
  void* memory = heap_caps_malloc(sizeof(Ears), MALLOC_CAP_SPIRAM);
  if (memory) s_ears = new (memory) Ears;
  s_state.error = memory ? es7210_begin(ES7210_GAIN_FULL_BASS) : "no memory for listening";
  // Above the helper that renders, below WiFi. A hop has to be done every 8 ms. A stack in
  // the external RAM forbids writing to the flash from this task, nothing else.
  if (!s_state.error && xTaskCreatePinnedToCoreWithCaps(listen, "music", 6144, nullptr, 10, &s_task, 0,
                                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
    s_state.error = "no memory for listening";
  }
  Serial.printf("music: %s\n", s_state.error ? s_state.error : "microphones ok");
}

void music_pause(bool pause) {
  if (!s_task || pause == s_pause) return;
  if (pause) {
    s_pause = true;
    for (int i = 0; i < 300 && !s_paused; i++) delay(1);
    return;
  }
  const char* const error = es7210_begin(s_gain);
  if (error) {
    Serial.printf("music: %s\n", error);
    portENTER_CRITICAL(&s_lock);
    s_state.error = error;
    portEXIT_CRITICAL(&s_lock);
    return;  // stays paused
  }
  s_pause = false;
  xTaskNotifyGive(s_task);
}

void music_tick(void) {
  if (s_pause) return;
  const float wanted = s_wanted_gain;
  if (wanted == s_gain) return;
  const float set = es7210_set_gain(wanted);
  s_wanted_gain = set;
  s_gain        = set;
}

void music_get(MusicState* out) {
  portENTER_CRITICAL(&s_lock);
  *out = s_state;
  portEXIT_CRITICAL(&s_lock);
}

#elif MUSIC_ENABLE  // the simulator on the Mac: made up music
// Four phrases that repeat: a fill of 4 beats without kick at the end of the first one, 8 beats at
// the end of the second, and the whole last one, so that the first one starts with a drop.
static const uint32_t kRound = 128;
static const struct { uint32_t from, to; } k_gaps[] = {{28, 32}, {56, 64}, {96, 128}};
#ifndef SIM_BPM  // make -C sim SIM_BPM=150
#define SIM_BPM 126
#endif
static const float kBeatMs = 60000.0f / SIM_BPM;

// So many times the user asked for the next gap or its end (sim/board.cpp).
__attribute__((weak)) uint32_t sim_music_skips(void) { return 0; }
// 0 = the gaps above; the user switches the kick: 1 = on, 2 = off.
__attribute__((weak)) uint32_t sim_music_kick(void) { return 0; }
// So many drops the user asked for. Each comes at once, as if the kick had been gone for 32 beats.
__attribute__((weak)) uint32_t sim_music_drops(void) { return 0; }
// The same for breaks that have already lasted for 32 beats. Needs sim_music_kick() == 2.
__attribute__((weak)) uint32_t sim_music_breaks(void) { return 0; }

// Beats since the start; every skip goes to two beats before the next change.
static float beats_now(void) {
  static uint32_t skips = 0, ahead = 0;
  float beats = millis() / kBeatMs + ahead;
  while (skips != sim_music_skips()) {
    skips++;
    const uint32_t place = (uint32_t)beats % kRound;
    uint32_t       next  = kRound + k_gaps[0].from;
    for (const auto& gap : k_gaps) {
      if (place + 2 < gap.to) next = min(next, gap.to);
      if (place + 2 < gap.from) next = min(next, gap.from);
    }
    ahead += next - 2 - place;
    beats += next - 2 - place;
  }
  return beats;
}

void music_begin(void) {}
void music_tick(void) {}
void music_pause(bool) {}
void music_get(MusicState* out) {
  static uint32_t back_ms = 0, back_after = 0;
  static uint32_t missing = 0;  // beats of the gap we are in
  const uint32_t ms    = millis();
  const float    beats = beats_now();
  const uint32_t n     = (uint32_t)beats;
  const float    phase = beats - n;
  const uint32_t place = n % kRound;
  const float    hit   = expf(-5 * phase);
  uint32_t       gone  = 0;  // beats of the present gap
  // The key counts from the next beat on.
  static uint32_t switched_n = 0, switched_gone = 0;
  if (n != switched_n) {
    switched_gone = sim_music_kick() == 2 ? missing + 1 : 0;
    switched_n    = n;
  }
  if (sim_music_kick()) {
    gone = switched_gone;
  } else {
    for (const auto& gap : k_gaps) {
      if (place >= gap.from && place < gap.to) gone = place - gap.from + 1;
    }
  }
  static uint32_t drops = 0, breaks = 0;
  if (breaks != sim_music_breaks()) {
    breaks = sim_music_breaks();
    gone = missing = switched_gone = max((uint32_t)32, gone);
  }
  if (drops != sim_music_drops()) {
    drops         = sim_music_drops();
    back_ms       = ms;
    back_after    = 32;
    gone = missing = switched_gone = 0;
  }
  if (gone) {
    missing = gone;
  } else if (missing && phase >= 0.35f) {  // the real one is heard as late
    back_ms    = ms;
    back_after = missing;
    missing    = 0;
  }
  *out = {};
  out->beat.locked      = n >= 8;
  out->beat.bpm         = SIM_BPM;
  out->beat.confidence  = 0.97f;
  out->beat.phase       = phase;
  out->beats            = n;
  out->count_ms         = ms - (uint32_t)(phase * kBeatMs);
  out->phrases          = n / 32;
  out->song.count       = n >= 8 ? n % 32 + 1 : 0;
  out->song.count_known = n >= 32;
  out->song.gone        = gone > 3 || (!gone && missing > 3);
  out->song.gone_beats  = !out->song.gone ? 0 : gone ? gone : missing;
  out->song.depth       = min(1.0f, out->song.gone_beats / 32.0f);
  static uint32_t kicks = 0, kick_n = 0;
  if (!gone && n != kick_n) {
    kick_n = n;
    kicks++;
  }
  out->kicks            = kicks;
  out->back_ms          = back_ms;
  out->back_after       = back_after;
  const float level[BAND_COUNT] = {gone ? 0.1f : hit, 0.3f + 0.4f * hit, 0.6f, 0.2f + 0.5f * fabsf(sinf(beats * 6.28f))};
  for (int b = 0; b < BAND_COUNT; b++) out->beat.level[b] = level[b];
  out->level_db[0] = -42;
  out->level_db[1] = -43;
  out->peak_db     = -25;
  out->gain        = 12;
}

#else
void music_begin(void) {}
void music_tick(void) {}
void music_pause(bool) {}
void music_get(MusicState* out) {
  *out = {};
  out->error = "switched off in config.h";
}
#endif
